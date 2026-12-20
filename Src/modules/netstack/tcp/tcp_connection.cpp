// One TCP connection's state machine (see tcp_connection.h)
#include "tcp/tcp_connection.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace netstack::tcp::detail {

constexpr std::uint32_t MAX_WINDOW = 0xFFFF;	// as a header has it: shifted by the scale, but not in a SYN
constexpr std::uint32_t MAX_CONGESTION_WINDOW = 16 * 1024 * 1024;	// never limits, never overflows

constexpr std::uint32_t smaller(const std::uint32_t a, const std::uint32_t b)
{
	return a < b ? a : b;
}

constexpr std::uint32_t larger(const std::uint32_t a, const std::uint32_t b)
{
	return a > b ? a : b;
}

bool is_due(const std::optional<std::uint32_t> &deadline, const std::uint32_t now)
{
	return deadline && static_cast<std::int32_t>(now - *deadline) >= 0;
}

// The earlier of two deadlines, as seen from now
std::optional<std::uint32_t> earlier(const std::optional<std::uint32_t> &a, const std::optional<std::uint32_t> &b,
	const std::uint32_t now)
{
	if (!a) {
		return b;
	}
	if (!b) {
		return a;
	}
	return static_cast<std::int32_t>(*a - now) <= static_cast<std::int32_t>(*b - now) ? a : b;
}

// The shift with which a header can say a window of size
std::uint8_t scale_for(const std::size_t size)
{
	std::uint8_t scale = 0;
	while (scale < MAX_WINDOW_SCALE && size >> scale > MAX_WINDOW) {
		++scale;
	}
	return scale;
}

} // namespace netstack::tcp::detail

namespace netstack::tcp {

std::optional<Header> reset_for(const Segment &segment)
{
	const auto &received = segment.header;
	if (received.flags.has(Flag::RST)) {
		return std::nullopt;
	}
	Header reset{.source_port = segment.destination.port, .destination_port = segment.source.port};
	if (received.flags.has(Flag::ACK)) {
		reset.sequence = received.acknowledgement;
		reset.flags = Flag::RST;
	} else {
		reset.acknowledgement = received.sequence + segment.length();
		reset.flags = Flags{Flag::RST} | Flag::ACK;
	}
	return reset;
}

void Connection::open(const TcpSettings &settings, const Endpoint &local, const Endpoint &remote,
	const SequenceNumber initial, const std::span<std::byte> send_buffer, const std::span<std::byte> receive_buffer,
	const std::uint32_t now,
	const std::uint32_t receive_most)
{
	namespace detail = netstack::tcp::detail;
	*this = Connection{};
	settings_ = settings;
	local_ = local;
	remote_ = remote;
	initial_send_ = initial;
	unacknowledged_ = initial;
	next_send_ = initial;
	highest_sent_ = initial;
	send_ring_ = ByteRing{send_buffer};
	receive_ring_ = ByteRing{receive_buffer};
	receive_most_ = receive_most > receive_buffer.size() ? receive_most : static_cast<std::uint32_t>(receive_buffer.size());
	send_mss_ = detail::smaller(settings.default_peer_mss, settings.mss);
	rto_ = RtoEstimator{{.initial = settings.initial_rto, .min = settings.min_rto, .max = settings.max_rto}};
	persist_interval_ = settings.zero_window_probe;
	opened_at_ = now;
	must_send_syn_ = true;
}

void Connection::connect(const TcpSettings &settings, const Endpoint &local, const Endpoint &remote,
	const SequenceNumber initial, const std::span<std::byte> send_buffer, const std::span<std::byte> receive_buffer,
	const std::uint32_t now,
	const std::uint32_t receive_most)
{
	open(settings, local, remote, initial, send_buffer, receive_buffer, now, receive_most);
	state_ = State::SYN_SENT;
}

bool Connection::accept(const TcpSettings &settings, const Segment &syn, const SequenceNumber initial,
	const std::span<std::byte> send_buffer, const std::span<std::byte> receive_buffer, const std::uint32_t now,
	const std::uint32_t receive_most)
{
	namespace detail = netstack::tcp::detail;
	const auto &flags = syn.header.flags;
	if (!flags.has(Flag::SYN) || flags.has(Flag::ACK) || flags.has(Flag::RST) || flags.has(Flag::FIN)) {
		return false;
	}
	open(settings, syn.destination, syn.source, initial, send_buffer, receive_buffer, now, receive_most);
	state_ = State::SYN_RECEIVED;
	offers_scale_ = syn.header.window_scale.has_value();
	if (offers_scale_) {
		send_scale_ = *syn.header.window_scale;
		receive_scale_ = detail::scale_for(receive_most_);
	}
	next_receive_ = syn.header.sequence + 1;
	advertised_edge_ = next_receive_;
	send_mss_ = detail::smaller(syn.header.mss.value_or(static_cast<std::uint16_t>(settings.default_peer_mss)), settings.mss);
	send_window_ = syn.header.window;
	largest_send_window_ = send_window_;
	window_update_sequence_ = syn.header.sequence;
	window_update_acknowledgement_ = initial;
	return true;
}

bool Connection::is_synchronized() const
{
	return state_ != State::CLOSED && state_ != State::SYN_SENT && state_ != State::SYN_RECEIVED;
}

SequenceNumber Connection::data_start() const
{
	return is_synchronized() ? unacknowledged_ : initial_send_ + 1;
}

SequenceNumber Connection::data_end() const
{
	return is_fin_queued_ ? fin_sequence_ : data_start() + send_ring_.size();
}

bool Connection::is_fin_sent() const
{
	return is_fin_queued_ && highest_sent_ > fin_sequence_;
}

bool Connection::is_fin_acknowledged() const
{
	return is_fin_queued_ && unacknowledged_ > fin_sequence_;
}

std::uint32_t Connection::in_flight() const
{
	return next_send_ - unacknowledged_;
}

bool Connection::has_unsent_data() const
{
	return !send_ring_.is_empty() || (is_fin_queued_ && !is_fin_acknowledged());
}

std::uint32_t Connection::writable() const
{
	if (is_fin_queued_) {
		return 0;
	}
	switch (state_) {
	case State::SYN_SENT:
	case State::SYN_RECEIVED:
	case State::ESTABLISHED:
	case State::CLOSE_WAIT:
		return send_ring_.free();
	default:
		return 0;
	}
}

std::uint32_t Connection::receive_window() const
{
	return advertised_edge_ > next_receive_ ? advertised_edge_ - next_receive_ : 0;
}

std::uint32_t Connection::most_to_advertise() const
{
	namespace detail = netstack::tcp::detail;
	const auto free = detail::smaller(receive_ring_.free(), detail::MAX_WINDOW << receive_scale_);
	return free >> receive_scale_ << receive_scale_;
}

std::uint32_t Connection::window_to_advertise()
{
	namespace detail = netstack::tcp::detail;
	// silly-window avoidance (RFC 9293 §3.8.6.2.2): open the window only by
	// a worthwhile amount, never shrink it
	const auto free = most_to_advertise();
	const auto open = receive_window();
	const auto worthwhile = detail::smaller(receive_ring_.capacity() / 2, settings_.mss);
	if (free > open && free - open >= worthwhile) {
		advertised_edge_ = next_receive_ + free;
		return free;
	}
	return open;
}

Header Connection::header_of(const Flags flags, const SequenceNumber sequence)
{
	return Header{.source_port = local_.port, .destination_port = remote_.port, .sequence = sequence,
		.acknowledgement = next_receive_, .flags = flags, 
		.window = static_cast<std::uint16_t>(window_to_advertise() >> receive_scale_), .urgent_pointer = 0,
		.mss = std::nullopt};
}

void Connection::acknowledge_now()
{
	if (immediate_ack_count_ == MAX_IMMEDIATE_ACKS) {
		immediate_acks_[MAX_IMMEDIATE_ACKS - 1] = next_receive_;	// the newest says the most
		return;
	}
	immediate_acks_[immediate_ack_count_++] = next_receive_;
}

bool Connection::wants_larger_receive_ring() const
{
	return receive_ring_.capacity() < receive_most_ && receive_ring_.size() > receive_ring_.capacity() / 2;
}

std::uint32_t Connection::next_receive_ring_size() const
{
	const auto doubled = receive_ring_.capacity() * 2;
	return doubled < receive_most_ ? doubled : receive_most_;
}

void Connection::grow_receive_ring(const std::span<std::byte> bigger)
{
	receive_ring_.move_to(bigger);
	must_acknowledge_ = true;	// the window can open: the peer may be waiting for it
}

void Connection::start_retransmit_timer(const std::uint32_t now)
{
	retransmit_deadline_ = now + rto_.rto();
}

void Connection::finish(const Ending ending)
{
	state_ = State::CLOSED;
	ending_ = ending;
	events_ = events_ | Event::CLOSED;
	send_ring_ = ByteRing{};
	receive_ring_ = ByteRing{};
	piece_count_ = 0;
	retransmit_deadline_.reset();
	persist_deadline_.reset();
	closing_deadline_.reset();
	first_retransmission_.reset();
	must_send_syn_ = false;
	must_retransmit_ = false;
	must_probe_ = false;
	must_acknowledge_ = false;
	immediate_ack_count_ = 0;
}

void Connection::enter_time_wait(const std::uint32_t now)
{
	state_ = State::TIME_WAIT;
	send_ring_ = ByteRing{};
	receive_ring_ = ByteRing{};
	piece_count_ = 0;
	retransmit_deadline_.reset();
	persist_deadline_.reset();
	first_retransmission_.reset();
	closing_deadline_ = now + settings_.time_wait;
}

void Connection::reset_now()
{
	reset_ = Header{.source_port = local_.port, .destination_port = remote_.port, .sequence = highest_sent_,
		.acknowledgement = next_receive_, .flags = Flags{Flag::RST} | Flag::ACK};
	finish(Ending::ABORTED);
}

void Connection::establish(const std::uint32_t now)
{
	namespace detail = netstack::tcp::detail;
	state_ = State::ESTABLISHED;
	events_ = events_ | Event::CONNECTED;
	must_send_syn_ = false;
	if (is_syn_retransmitted_ && !rto_.has_sample()) {
		rto_.set_rto(settings_.syn_retry_rto);
	}
	congestion_window_ = (is_syn_retransmitted_ ? 1 : settings_.initial_window) * send_mss_;
	// high at first (RFC 5681 §3.1): the largest window the peer can say
	slow_start_threshold_ = detail::smaller(detail::MAX_WINDOW << send_scale_, detail::MAX_CONGESTION_WINDOW);
	retransmissions_ = 0;
	first_retransmission_.reset();
	if (unacknowledged_ == highest_sent_) {
		retransmit_deadline_.reset();
	} else {
		start_retransmit_timer(now);
	}
}

// Sending

std::optional<Outgoing> Connection::next_segment(const std::uint32_t now)
{
	auto out = choose_segment(now);
	if (out) {
		++statistics_.segments_sent;
	}
	return out;
}

std::optional<Outgoing> Connection::choose_segment(const std::uint32_t now)
{
	namespace detail = netstack::tcp::detail;
	if (reset_) {
		const auto reset = *reset_;
		reset_.reset();
		return Outgoing{.header = reset};
	}
	if (state_ == State::CLOSED) {
		return std::nullopt;
	}
	if (must_send_syn_) {
		must_send_syn_ = false;
		auto header = header_of(state_ == State::SYN_SENT ? Flags{Flag::SYN} : Flags{Flag::SYN} | Flag::ACK, initial_send_);
		// a SYN's window is never scaled (RFC 7323 §2.2); the next segment says the rest
		const auto window = detail::smaller(receive_ring_.free(), detail::MAX_WINDOW);
		header.window = static_cast<std::uint16_t>(window);
		if (state_ == State::SYN_RECEIVED) {
			advertised_edge_ = next_receive_ + window;
		}
		if (offers_scale_) {
			header.window_scale = detail::scale_for(receive_most_);
		}
		header.mss = static_cast<std::uint16_t>(settings_.mss);
		next_send_ = initial_send_ + 1;
		highest_sent_ = next_send_;
		if (!retransmit_deadline_) {
			start_retransmit_timer(now);
		}
		if (!is_syn_retransmitted_) {
			is_timing_ = true;
			timed_sequence_ = next_send_;
			timed_at_ = now;
		}
		return Outgoing{.header = header};
	}
	if (state_ == State::SYN_SENT) {
		return std::nullopt;
	}
	if (immediate_ack_count_ > 0) {
		// highest_sent_, not next_send_: after that went back, the peer may have
		// more already, and takes no ACK from a segment before its window
		auto header = header_of(Flag::ACK, highest_sent_);
		header.acknowledgement = immediate_acks_[0];
		for (std::uint32_t i = 1; i < immediate_ack_count_; ++i) {
			immediate_acks_[i - 1] = immediate_acks_[i];
		}
		--immediate_ack_count_;
		if (immediate_ack_count_ == 0 && header.acknowledgement == next_receive_) {
			must_acknowledge_ = false;
			unacknowledged_segments_ = 0;
		}
		return Outgoing{.header = header};
	}
	if (state_ == State::SYN_RECEIVED) {
		return std::nullopt;
	}
	if (must_retransmit_) {
		must_retransmit_ = false;
		const std::uint32_t length = detail::smaller(send_mss_, send_ring_.size());
		auto flags = Flags{Flag::ACK};
		if (is_fin_sent() && unacknowledged_ + length == fin_sequence_) {
			flags = flags | Flag::FIN;
		}
		if (length > 0) {
			flags = flags | Flag::PSH;
		}
		if (length > 0 || flags.has(Flag::FIN)) {
			must_acknowledge_ = false;
			unacknowledged_segments_ = 0;
			return Outgoing{.header = header_of(flags, unacknowledged_), .data_offset = 0, .data_length = length};
		}
	}
	if (must_probe_) {
		must_probe_ = false;
		++statistics_.zero_window_probes;
		return Outgoing{.header = header_of(Flag::ACK, unacknowledged_ - 1)};
	}
	if (auto data = next_data_segment(now)) {
		return data;
	}
	if (must_acknowledge_ || unacknowledged_segments_ > 0) {
		must_acknowledge_ = false;
		unacknowledged_segments_ = 0;
		return Outgoing{.header = header_of(Flag::ACK, highest_sent_)};
	}
	return std::nullopt;
}

std::optional<Outgoing> Connection::next_data_segment(const std::uint32_t now)
{
	namespace detail = netstack::tcp::detail;
	switch (state_) {
	case State::ESTABLISHED:
	case State::CLOSE_WAIT:
	case State::FIN_WAIT_1:
	case State::CLOSING:
	case State::LAST_ACK:
		break;
	default:
		return std::nullopt;
	}
	const auto end = data_start() + send_ring_.size();
	const std::uint32_t unsent = next_send_ < end ? end - next_send_ : 0;
	const bool is_fin_due = is_fin_queued_ && next_send_ <= fin_sequence_;
	if (unsent == 0 && !is_fin_due) {
		return std::nullopt;
	}
	const auto window = detail::smaller(send_window_, congestion_window_);
	const auto flight = in_flight();
	const std::uint32_t usable = window > flight ? window - flight : 0;
	const auto length = detail::smaller(detail::smaller(send_mss_, unsent), usable);
	// sender's silly-window avoidance (Nagle is off: all that is queued may go)
	const bool is_worthwhile = length == send_mss_ || length == unsent || length >= largest_send_window_ / 2
		|| must_override_window_;
	if (unsent > 0 && (length == 0 || !is_worthwhile)) {
		if (flight == 0 && !persist_deadline_) {
			persist_deadline_ = now + persist_interval_;
		}
		return std::nullopt;
	}
	must_override_window_ = false;
	const auto sequence = next_send_;
	auto flags = Flags{Flag::ACK};
	if (length > 0 && length == unsent) {
		flags = flags | Flag::PSH;
	}
	const bool has_fin = is_fin_due && length == unsent;
	if (has_fin) {
		flags = flags | Flag::FIN;
	}
	const bool is_new = next_send_ == highest_sent_;
	next_send_ += length + (has_fin ? 1 : 0);
	if (next_send_ > highest_sent_) {
		highest_sent_ = next_send_;
	}
	if (!retransmit_deadline_) {
		start_retransmit_timer(now);
	}
	if (is_new && !is_timing_) {
		is_timing_ = true;
		timed_sequence_ = next_send_;
		timed_at_ = now;
	}
	if (length > 0) {
		persist_deadline_.reset();
	}
	must_acknowledge_ = false;
	unacknowledged_segments_ = 0;
	return Outgoing{.header = header_of(flags, sequence), .data_offset = sequence - data_start(), .data_length = length};
}

// Receiving

bool Connection::is_acceptable(const Segment &segment) const
{
	const auto length = segment.length();
	const auto window = receive_window();
	const auto sequence = segment.header.sequence;
	if (length == 0) {
		return window == 0 ? sequence == next_receive_ : is_in_window(sequence, next_receive_, window);
	}
	return window != 0
		&& (is_in_window(sequence, next_receive_, window) || is_in_window(sequence + length - 1, next_receive_, window));
}

void Connection::on_segment(const Segment &segment, const std::uint32_t now)
{
	const auto &header = segment.header;
	if (state_ == State::CLOSED) {
		return;
	}
	if (state_ == State::SYN_SENT) {
		on_segment_in_syn_sent(segment, now);
		return;
	}
	if (state_ == State::SYN_RECEIVED && header.flags.has(Flag::SYN) && !header.flags.has(Flag::ACK)
		&& !header.flags.has(Flag::RST) && header.sequence + 1 == next_receive_) {
		must_send_syn_ = true;	// the peer's SYN again: our SYN-ACK was lost
		return;
	}
	if (!is_acceptable(segment)) {
		if (!header.flags.has(Flag::RST)) {
			acknowledge_now();
			if (state_ == State::TIME_WAIT && header.flags.has(Flag::FIN)) {
				closing_deadline_ = now + settings_.time_wait;	// the peer's FIN again: our ACK was lost
			}
		}
		return;
	}
	if (header.flags.has(Flag::RST)) {
		on_reset(segment);
		return;
	}
	if (header.flags.has(Flag::SYN)) {
		++statistics_.challenge_acks;	// RFC 5961 §4
		acknowledge_now();
		return;
	}
	if (!header.flags.has(Flag::ACK) || !on_acknowledgement(segment, now) || state_ == State::CLOSED) {
		return;
	}
	on_data(segment);
	if (header.flags.has(Flag::FIN)) {
		early_fin_ = header.sequence + static_cast<std::uint32_t>(segment.payload.size());
	}
	if (state_ != State::CLOSED && !has_fin_ && early_fin_ == next_receive_) {
		on_fin(now);
	}
}

void Connection::on_segment_in_syn_sent(const Segment &segment, const std::uint32_t now)
{
	namespace detail = netstack::tcp::detail;
	const auto &header = segment.header;
	const bool has_ack = header.flags.has(Flag::ACK);
	if (has_ack && (header.acknowledgement <= initial_send_ || header.acknowledgement > highest_sent_)) {
		if (!header.flags.has(Flag::RST)) {
			reset_ = Header{.source_port = local_.port, .destination_port = remote_.port,
				.sequence = header.acknowledgement, .flags = Flag::RST};
		}
		return;
	}
	if (header.flags.has(Flag::RST)) {
		if (has_ack) {
			finish(Ending::REFUSED);
		}
		return;
	}
	if (!header.flags.has(Flag::SYN)) {
		return;
	}
	offers_scale_ = header.window_scale.has_value();
	if (offers_scale_) {
		send_scale_ = *header.window_scale;
		receive_scale_ = detail::scale_for(receive_most_);
	}
	next_receive_ = header.sequence + 1;
	advertised_edge_ = next_receive_ + detail::smaller(receive_ring_.free(), detail::MAX_WINDOW);
	send_mss_ = detail::smaller(header.mss.value_or(static_cast<std::uint16_t>(settings_.default_peer_mss)), settings_.mss);
	send_window_ = header.window;
	largest_send_window_ = send_window_;
	window_update_sequence_ = header.sequence;
	window_update_acknowledgement_ = header.acknowledgement;
	if (!has_ack) {
		state_ = State::SYN_RECEIVED;	// a simultaneous open: our SYN again, with ACK
		opened_at_ = now;
		must_send_syn_ = true;
		return;
	}
	unacknowledged_ = header.acknowledgement;
	if (is_timing_) {
		rto_.on_sample(now - timed_at_);
		is_timing_ = false;
	}
	establish(now);
	acknowledge_now();
}

void Connection::on_reset(const Segment &segment)
{
	if (segment.header.sequence != next_receive_) {
		++statistics_.challenge_acks;	// in the window but not exactly next: RFC 5961 §3
		acknowledge_now();
		return;
	}
	finish(Ending::RESET);
}

bool Connection::on_acknowledgement(const Segment &segment, const std::uint32_t now)
{
	namespace detail = netstack::tcp::detail;
	const auto &header = segment.header;
	const auto acknowledged = header.acknowledgement;
	const auto window = std::uint32_t{header.window} << send_scale_;
	if (state_ == State::SYN_RECEIVED) {
		if (acknowledged <= unacknowledged_ || acknowledged > highest_sent_) {
			reset_ = Header{.source_port = local_.port, .destination_port = remote_.port, .sequence = acknowledged,
				.flags = Flag::RST};
			return false;
		}
		unacknowledged_ = acknowledged;
		if (is_timing_) {
			rto_.on_sample(now - timed_at_);
			is_timing_ = false;
		}
		send_window_ = window;
		largest_send_window_ = detail::larger(largest_send_window_, send_window_);
		window_update_sequence_ = header.sequence;
		window_update_acknowledgement_ = acknowledged;
		establish(now);
	}
	if (acknowledged > highest_sent_) {
		acknowledge_now();	// acknowledges what was never sent
		return false;
	}
	if (acknowledged < unacknowledged_ && unacknowledged_ - acknowledged > largest_send_window_) {
		++statistics_.challenge_acks;	// too old to be real: RFC 5961 §5
		acknowledge_now();
		return false;
	}
	if (acknowledged > unacknowledged_) {
		on_new_acknowledgement(acknowledged, now);
	} else if (acknowledged == unacknowledged_ && unacknowledged_ < highest_sent_ && segment.payload.empty()
		&& !header.flags.has(Flag::SYN) && !header.flags.has(Flag::FIN) && window == send_window_) {
		on_duplicate_acknowledgement();
	}
	if (acknowledged >= unacknowledged_ && (window_update_sequence_ < header.sequence
		|| (window_update_sequence_ == header.sequence && window_update_acknowledgement_ <= acknowledged))) {
		send_window_ = window;
		largest_send_window_ = detail::larger(largest_send_window_, send_window_);
		window_update_sequence_ = header.sequence;
		window_update_acknowledgement_ = acknowledged;
		if (send_window_ > 0 && persist_deadline_) {
			persist_deadline_.reset();
			persist_interval_ = settings_.zero_window_probe;
		}
	}
	if (is_fin_acknowledged()) {
		switch (state_) {
		case State::FIN_WAIT_1:
			state_ = State::FIN_WAIT_2;
			closing_deadline_ = now + settings_.time_wait;	// how long to wait for the peer's FIN
			break;
		case State::CLOSING:
			enter_time_wait(now);
			break;
		case State::LAST_ACK:
			finish(Ending::CLOSED);
			return false;
		default:
			break;
		}
	}
	return true;
}

void Connection::on_new_acknowledgement(const SequenceNumber acknowledged, const std::uint32_t now)
{
	namespace detail = netstack::tcp::detail;
	const std::uint32_t newly = acknowledged - unacknowledged_;
	const auto start = data_start();
	const std::uint32_t data = acknowledged > start ? detail::smaller(acknowledged - start, send_ring_.size()) : 0;
	send_ring_.consume(data);
	if (data > 0) {
		events_ = events_ | Event::SENT;
	}
	if (is_timing_ && acknowledged >= timed_sequence_) {
		rto_.on_sample(now - timed_at_);
		is_timing_ = false;
	}
	// a partial ACK ends fast recovery too, but says the peer lacks more than
	// the one segment: it may drop what came after a loss (as this stack
	// does), so everything from SND.UNA goes again, within the window
	const bool is_partial = is_in_fast_recovery_ && acknowledged < recovery_point_;
	if (is_in_fast_recovery_) {
		congestion_window_ = slow_start_threshold_;	// deflate (RFC 5681 §3.2 step 6)
		is_in_fast_recovery_ = false;
	} else if (congestion_window_ < slow_start_threshold_) {
		congestion_window_ += detail::smaller(newly, send_mss_);	// slow start
	} else {
		congestion_window_ += detail::larger(1, send_mss_ * send_mss_ / congestion_window_);	// congestion avoidance
	}
	congestion_window_ = detail::smaller(congestion_window_, detail::MAX_CONGESTION_WINDOW);
	duplicate_acks_ = 0;
	unacknowledged_ = acknowledged;
	if (next_send_ < unacknowledged_ || is_partial) {
		next_send_ = unacknowledged_;
	}
	if (has_recovery_point_ && unacknowledged_ >= recovery_point_) {
		has_recovery_point_ = false;
	}
	retransmissions_ = 0;
	first_retransmission_.reset();
	if (unacknowledged_ < highest_sent_) {
		start_retransmit_timer(now);	// RFC 6298 (5.3)
	} else {
		retransmit_deadline_.reset();
	}
}

void Connection::on_duplicate_acknowledgement()
{
	namespace detail = netstack::tcp::detail;
	++statistics_.duplicate_acks_received;
	++duplicate_acks_;
	if (is_in_fast_recovery_) {
		congestion_window_ = detail::smaller(congestion_window_ + send_mss_, detail::MAX_CONGESTION_WINDOW);
		return;
	}
	if (duplicate_acks_ != settings_.duplicate_acks || has_recovery_point_) {
		return;
	}
	// fast retransmit (RFC 5681 §3.2); a second loss in this window waits for the timer
	slow_start_threshold_ = detail::larger(in_flight() / 2, 2 * send_mss_);
	congestion_window_ = slow_start_threshold_ + settings_.duplicate_acks * send_mss_;
	is_in_fast_recovery_ = true;
	recovery_point_ = highest_sent_;
	has_recovery_point_ = true;
	must_retransmit_ = true;
	is_timing_ = false;
	++statistics_.fast_retransmits;
}

void Connection::on_data(const Segment &segment)
{
	namespace detail = netstack::tcp::detail;
	if (segment.payload.empty()) {
		return;
	}
	switch (state_) {
	case State::ESTABLISHED:
	case State::FIN_WAIT_1:
	case State::FIN_WAIT_2:
		break;
	default:
		return;	// after the peer's FIN: nothing more counts
	}
	const auto start = segment.header.sequence;
	const auto size = static_cast<std::uint32_t>(segment.payload.size());
	if (start > next_receive_) {
		keep_out_of_order(segment);
		acknowledge_now();	// a duplicate ACK: the peer's fast retransmit
		return;
	}
	const std::uint32_t old = next_receive_ - start;
	if (old >= size) {
		return;
	}
	if (is_fin_queued_) {
		reset_now();	// new data the application will never read (RFC 2525)
		return;
	}
	const auto fresh = segment.payload.subspan(old);
	const auto room = detail::smaller(receive_window(), receive_ring_.free());
	const auto taken = receive_ring_.write(fresh.first(detail::smaller(static_cast<std::uint32_t>(fresh.size()), room)));
	next_receive_ += taken;
	const bool had_pieces = piece_count_ != 0;
	take_kept();
	if (taken > 0) {
		events_ = events_ | Event::DATA;
	}
	if (taken < fresh.size()) {
		acknowledge_now();	// past the window
		return;
	}
	if (++unacknowledged_segments_ >= settings_.ack_every || had_pieces) {	// at once while a gap closes (RFC 5681 §4.2)
		acknowledge_now();
		unacknowledged_segments_ = 0;
		must_acknowledge_ = false;
		return;
	}
	must_acknowledge_ = true;
}

void Connection::keep_out_of_order(const Segment &segment)
{
	namespace detail = netstack::tcp::detail;
	const std::uint32_t offset = segment.header.sequence - next_receive_;
	const auto room = detail::smaller(receive_window(), receive_ring_.free());
	// after the application closed nothing is kept: data it won't read is
	// answered with a reset once it is its turn (on_data)
	if (is_fin_queued_ || offset >= room) {
		++statistics_.out_of_order_dropped;
		return;
	}
	const auto kept = segment.payload.first(detail::smaller(static_cast<std::uint32_t>(segment.payload.size()), room - offset));
	Piece added{segment.header.sequence, segment.header.sequence + static_cast<std::uint32_t>(kept.size())};
	// the pieces [first, last) it touches become one with it
	std::uint32_t first = 0;
	while (first < piece_count_ && pieces_[first].end < added.start) {
		++first;
	}
	auto last = first;
	while (last < piece_count_ && pieces_[last].start <= added.end) {
		added.start = pieces_[last].start < added.start ? pieces_[last].start : added.start;
		added.end = pieces_[last].end > added.end ? pieces_[last].end : added.end;
		++last;
	}
	if (first == last && piece_count_ == MAX_PIECES) {
		++statistics_.out_of_order_dropped;
		return;
	}
	receive_ring_.place(offset, kept);	// it fits: offset and its size are within the free room
	if (first == last) {
		for (auto i = piece_count_; i > first; --i) {
			pieces_[i] = pieces_[i - 1];
		}
		++piece_count_;
	} else {
		const auto merged = last - first - 1;
		for (auto i = last; i < piece_count_; ++i) {
			pieces_[i - merged] = pieces_[i];
		}
		piece_count_ -= merged;
	}
	pieces_[first] = added;
	++statistics_.out_of_order_kept;
}

void Connection::take_kept()
{
	std::uint32_t reached = 0;
	while (reached < piece_count_ && pieces_[reached].start <= next_receive_) {
		if (pieces_[reached].end > next_receive_) {
			receive_ring_.extend(pieces_[reached].end - next_receive_);
			next_receive_ = pieces_[reached].end;
		}
		++reached;
	}
	for (auto i = reached; i < piece_count_; ++i) {
		pieces_[i - reached] = pieces_[i];
	}
	piece_count_ -= reached;
}

void Connection::on_fin(const std::uint32_t now)
{
	next_receive_ += 1;
	has_fin_ = true;
	events_ = events_ | Event::PEER_CLOSED;
	acknowledge_now();
	must_acknowledge_ = false;
	unacknowledged_segments_ = 0;
	switch (state_) {
	case State::ESTABLISHED:
		state_ = State::CLOSE_WAIT;
		break;
	case State::FIN_WAIT_1:
		state_ = State::CLOSING;
		break;
	case State::FIN_WAIT_2:
		enter_time_wait(now);
		break;
	default:
		break;
	}
}

// Time

std::optional<std::uint32_t> Connection::deadline(const std::uint32_t now) const
{
	namespace detail = netstack::tcp::detail;
	auto earliest = detail::earlier(retransmit_deadline_, persist_deadline_, now);
	earliest = detail::earlier(earliest, closing_deadline_, now);
	if (first_retransmission_) {
		earliest = detail::earlier(earliest, *first_retransmission_ + settings_.retransmit_timeout, now);
	}
	if (state_ == State::SYN_SENT) {
		earliest = detail::earlier(earliest, opened_at_ + settings_.connect_timeout, now);
	} else if (state_ == State::SYN_RECEIVED) {
		earliest = detail::earlier(earliest, opened_at_ + settings_.handshake_timeout, now);
	}
	return earliest;
}

void Connection::on_time(const std::uint32_t now)
{
	namespace detail = netstack::tcp::detail;
	if (state_ == State::CLOSED) {
		return;
	}
	if ((state_ == State::SYN_SENT && now - opened_at_ >= settings_.connect_timeout)
		|| (state_ == State::SYN_RECEIVED && now - opened_at_ >= settings_.handshake_timeout)
		|| (first_retransmission_ && now - *first_retransmission_ >= settings_.retransmit_timeout)) {
		finish(Ending::TIMED_OUT);
		return;
	}
	if (detail::is_due(closing_deadline_, now)) {
		finish(Ending::CLOSED);	// TIME-WAIT is over, or the peer never sent its FIN
		return;
	}
	if (detail::is_due(retransmit_deadline_, now)) {
		on_retransmit_timeout(now);
	}
	if (state_ != State::CLOSED && detail::is_due(persist_deadline_, now)) {
		on_persist_timeout();
	}
}

void Connection::on_retransmit_timeout(const std::uint32_t now)
{
	namespace detail = netstack::tcp::detail;
	retransmit_deadline_.reset();
	++statistics_.retransmit_timeouts;
	is_timing_ = false;	// Karn: nothing retransmitted is timed
	rto_.back_off();
	if (++retransmissions_ == settings_.retransmit_warn) {
		events_ = events_ | Event::ASK_NEIGHBOUR;
	}
	if (state_ == State::SYN_SENT || state_ == State::SYN_RECEIVED) {
		if (retransmissions_ > settings_.syn_retries) {
			finish(Ending::TIMED_OUT);
			return;
		}
		is_syn_retransmitted_ = true;
		must_send_syn_ = true;
		return;
	}
	if (!first_retransmission_) {
		first_retransmission_ = now;
		slow_start_threshold_ = detail::larger(in_flight() / 2, 2 * send_mss_);	// RFC 5681 (4)
	}
	congestion_window_ = send_mss_;	// the loss window
	is_in_fast_recovery_ = false;
	duplicate_acks_ = 0;
	must_retransmit_ = false;
	next_send_ = unacknowledged_;	// everything from SND.UNA again, in slow start
}

void Connection::on_persist_timeout()
{
	namespace detail = netstack::tcp::detail;
	persist_deadline_.reset();
	if (send_window_ == 0) {
		must_probe_ = true;
	} else {
		must_override_window_ = true;	// a small window: send what fits
	}
	persist_interval_ = detail::smaller(persist_interval_ * 2, settings_.max_rto);
}

// The application

std::uint32_t Connection::send(const std::span<const std::byte> data)
{
	const auto room = writable();
	return room == 0 ? 0 : send_ring_.write(data.first(data.size() < room ? data.size() : room));
}

std::uint32_t Connection::receive(const std::span<std::byte> out)
{
	namespace detail = netstack::tcp::detail;
	const auto was_open = receive_window();
	const auto count = receive_ring_.read(out);
	if (count > 0 && state_ != State::CLOSED) {
		// a window update once a small window can open by a worthwhile amount
		const auto worthwhile = detail::smaller(receive_ring_.capacity() / 2, settings_.mss);
		const auto free = most_to_advertise();
		if (was_open < worthwhile && free >= was_open + worthwhile) {
			must_acknowledge_ = true;
		}
	}
	return count;
}

void Connection::close()
{
	switch (state_) {
	case State::SYN_SENT:
		finish(Ending::CLOSED);
		break;
	case State::SYN_RECEIVED:
		reset_now();
		break;
	case State::ESTABLISHED:
	case State::CLOSE_WAIT:
		if (!receive_ring_.is_empty()) {
			reset_now();	// unread data (RFC 2525)
			break;
		}
		fin_sequence_ = data_end();
		is_fin_queued_ = true;
		state_ = state_ == State::ESTABLISHED ? State::FIN_WAIT_1 : State::LAST_ACK;
		break;
	default:
		break;
	}
}

void Connection::abort()
{
	switch (state_) {
	case State::SYN_RECEIVED:
	case State::ESTABLISHED:
	case State::FIN_WAIT_1:
	case State::FIN_WAIT_2:
	case State::CLOSE_WAIT:
		reset_now();
		break;
	case State::CLOSED:
		break;
	default:
		finish(Ending::ABORTED);
		break;
	}
}

bool Connection::accepts_new_syn(const Segment &syn) const
{
	const auto &flags = syn.header.flags;
	return state_ == State::TIME_WAIT && flags.has(Flag::SYN) && !flags.has(Flag::ACK) && !flags.has(Flag::RST)
		&& syn.header.sequence > next_receive_;
}

Events Connection::take_events()
{
	const auto taken = events_;
	events_ = Events{};
	return taken;
}

} // namespace netstack::tcp
