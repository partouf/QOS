#pragma once

// One TCP connection (RFC 9293), as a state machine without I/O: it is
// given segments, the application's data and calls, and the time, and it
// says which segments to send and what happened. It never touches a
// device, a lock or a clock, so it is tested on the host against itself
// through a simulated network (tools/tests/tcp_connection_test.cpp).
//
//   netstack::tcp::Connection connection;
//   connection.connect(settings, local, remote, iss, send_buffer, receive_buffer, now);
//   while (const auto out = connection.next_segment(now)) {
//       ... out->header, and out->data_length bytes of connection.send_ring() from out->data_offset ...
//   }
//   connection.on_segment(segment, now);	// a tcp::Segment for this connection
//   connection.on_time(now);			// when connection.deadline(now) is due
//
// What it does: the three-way handshake (also a simultaneous open), the
// MSS and window scale options (RFC 7323), ordered byte streams over two rings it is given (send:
// from SND.UNA on, kept until acknowledged; receive: an out-of-order
// segment is answered with a duplicate ACK and kept in its place until the
// gap before it closes, up to MAX_PIECES pieces),
// retransmission with RFC 6298's timer (go back to SND.UNA on expiry),
// RFC 5681's congestion control (initial window, slow start, congestion
// avoidance, fast retransmit and recovery on duplicate ACKs, Reno without
// NewReno's partial ACKs), the receive window with silly-window avoidance
// on both sides, zero-window probes (a segment one before SND.UNA, which
// the peer answers with an ACK) with back-off, every closing sequence,
// resets with RFC 5961's checks (challenge ACKs), and RFC 2525's reset
// when the application closes with unread data or data arrives after it
// closed. Left out: urgent data (acknowledged, ignored),
// SACK, timestamps, keep-alive. Every number comes from TcpSettings.
// Times are milliseconds modulo 2^32.

#include "tcp/byte_ring.h"
#include "tcp/tcp_segment.h"
#include "tcp/tcp_sequence.h"
#include "tcp/tcp_settings.h"
#include "tcp/tcp_timer.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace netstack::tcp {

enum class State : std::uint8_t {
	CLOSED,
	SYN_SENT,
	SYN_RECEIVED,
	ESTABLISHED,
	FIN_WAIT_1,
	FIN_WAIT_2,
	CLOSE_WAIT,
	CLOSING,
	LAST_ACK,
	TIME_WAIT,
};

// Why a connection is CLOSED
enum class Ending : std::uint8_t {
	NONE,		// not closed (or never opened)
	CLOSED,		// both sides closed in order
	RESET,		// the peer reset it
	REFUSED,	// the peer answered the SYN with a reset
	TIMED_OUT,	// retransmissions went unanswered, or the handshake took too long
	ABORTED,	// this side reset it (abort, or closing with unread data)
};

// What happened since the events were last taken
enum class Event : std::uint8_t {
	CONNECTED = 0x01,	// ESTABLISHED
	DATA = 0x02,		// there is more to read
	PEER_CLOSED = 0x04,	// the peer's FIN: nothing more comes after what is there
	SENT = 0x08,		// data was acknowledged: the send ring has room again
	CLOSED = 0x10,		// CLOSED (ending() says why)
	ASK_NEIGHBOUR = 0x20,	// retransmit_warn retransmissions in a row: ask for the next hop's MAC again
};

class Events {
public:
	constexpr Events() = default;
	constexpr Events(const Event event) : bits_{static_cast<std::uint8_t>(event)} {}

	constexpr bool has(const Event event) const { return (bits_ & static_cast<std::uint8_t>(event)) != 0; }
	constexpr bool is_empty() const { return bits_ == 0; }
	friend constexpr Events operator|(const Events a, const Events b)
	{
		Events events;
		events.bits_ = static_cast<std::uint8_t>(a.bits_ | b.bits_);
		return events;
	}

private:
	std::uint8_t bits_ = 0;
};

// A segment to send: the header (ports and all), and which bytes of the
// send ring are its payload
struct Outgoing {
	Header header;
	std::uint32_t data_offset = 0;	// from the ring's start
	std::uint32_t data_length = 0;
};

// Counts, for tests and for looking at a connection
struct Statistics {
	std::uint32_t segments_sent = 0;
	std::uint32_t retransmit_timeouts = 0;	// the timer expired (SYN included)
	std::uint32_t fast_retransmits = 0;
	std::uint32_t duplicate_acks_received = 0;
	std::uint32_t out_of_order_kept = 0;
	std::uint32_t out_of_order_dropped = 0;	// beyond the window, or one piece too many
	std::uint32_t zero_window_probes = 0;
	std::uint32_t challenge_acks = 0;
};

class Connection {
public:
	Connection() = default;

	// Open actively: SYN-SENT, the SYN goes out with the next next_segment.
	// The buffers become the rings. receive_most: how large the receive
	// ring may grow (grow_receive_ring; 0: it stays receive_buffer's size),
	// for the window scale the SYN offers.
	void connect(const TcpSettings &settings, const Endpoint &local, const Endpoint &remote, SequenceNumber initial,
		std::span<std::byte> send_buffer, std::span<std::byte> receive_buffer, std::uint32_t now, std::uint32_t receive_most = 0);

	// Open passively from a SYN that reached a listener: SYN-RECEIVED, the
	// SYN-ACK goes out with the next next_segment; false (and nothing
	// changed) if syn is no SYN (or has ACK, RST or FIN)
	bool accept(const TcpSettings &settings, const Segment &syn, SequenceNumber initial, std::span<std::byte> send_buffer,
		std::span<std::byte> receive_buffer, std::uint32_t now, std::uint32_t receive_most = 0);

	// Whether the receive ring wants to be larger: more than half of it holds
	// what the program hasn't read (data comes faster than it is taken), and
	// it is below receive_most. Its next size then (twice, at most that).
	[[nodiscard]] bool wants_larger_receive_ring() const;
	[[nodiscard]] std::uint32_t next_receive_ring_size() const;
	// The receive ring moved into bigger (what it holds kept, out-of-order
	// pieces too): the window can open further; the old buffer is the
	// caller's again
	void grow_receive_ring(std::span<std::byte> bigger);

	// A segment for this connection (its endpoints are this connection's)
	void on_segment(const Segment &segment, std::uint32_t now);

	// Run the timers that are due
	void on_time(std::uint32_t now);

	// The application: send (how much the send ring took), receive (how
	// much was read; 0 with nothing there), close (a FIN after the data;
	// with unread data a reset instead), abort (a reset)
	std::uint32_t send(std::span<const std::byte> data);
	std::uint32_t receive(std::span<std::byte> out);
	void close();
	void abort();

	// The next segment to send, nothing when there is none; call it until
	// nothing comes (copy the payload out of send_ring() before calling
	// anything else)
	[[nodiscard]] std::optional<Outgoing> next_segment(std::uint32_t now);
	[[nodiscard]] const ByteRing &send_ring() const { return send_ring_; }

	// When on_time should run next (the earliest timer, compared from
	// now), nothing if no timer runs
	[[nodiscard]] std::optional<std::uint32_t> deadline(std::uint32_t now) const;

	// What happened since the last call
	[[nodiscard]] Events take_events();

	[[nodiscard]] State state() const { return state_; }
	[[nodiscard]] Ending ending() const { return ending_; }
	[[nodiscard]] const Endpoint &local() const { return local_; }
	[[nodiscard]] const Endpoint &remote() const { return remote_; }
	[[nodiscard]] std::uint32_t readable() const { return receive_ring_.size(); }
	[[nodiscard]] std::uint32_t writable() const;	// what send would take now
	[[nodiscard]] bool has_peer_closed() const { return has_fin_; }
	[[nodiscard]] bool is_closed_by_application() const { return is_fin_queued_; }
	[[nodiscard]] bool has_unsent_data() const;	// data or a FIN not yet acknowledged
	[[nodiscard]] std::uint32_t send_mss() const { return send_mss_; }
	[[nodiscard]] std::uint32_t congestion_window() const { return congestion_window_; }
	[[nodiscard]] std::uint32_t retransmission_timeout() const { return rto_.rto(); }
	[[nodiscard]] const Statistics &statistics() const { return statistics_; }

	// Whether a reset is waiting to go out (then it isn't done yet, even CLOSED)
	[[nodiscard]] bool has_reset_pending() const { return reset_.has_value(); }

	// Whether a new SYN for the same endpoints may end its TIME-WAIT and
	// start a new connection (RFC 6191 without timestamps: its sequence
	// number lies beyond what this one received)
	[[nodiscard]] bool accepts_new_syn(const Segment &syn) const;

	// Whether it still needs the buffers it was given (not in TIME-WAIT or
	// CLOSED: they can go back)
	[[nodiscard]] bool holds_buffers() const { return send_ring_.capacity() != 0; }

private:
	void open(const TcpSettings &settings, const Endpoint &local, const Endpoint &remote, SequenceNumber initial,
		std::span<std::byte> send_buffer, std::span<std::byte> receive_buffer, std::uint32_t now, std::uint32_t receive_most);
	void on_segment_in_syn_sent(const Segment &segment, std::uint32_t now);
	bool is_acceptable(const Segment &segment) const;
	void on_reset(const Segment &segment);
	bool on_acknowledgement(const Segment &segment, std::uint32_t now);
	void on_new_acknowledgement(SequenceNumber acknowledged, std::uint32_t now);
	void on_duplicate_acknowledgement();
	void on_data(const Segment &segment);
	void keep_out_of_order(const Segment &segment);
	void take_kept();	// the kept pieces the stream has reached now
	void on_fin(std::uint32_t now);
	void establish(std::uint32_t now);
	void finish(Ending ending);
	void enter_time_wait(std::uint32_t now);
	void reset_now();
	void acknowledge_now();
	void start_retransmit_timer(std::uint32_t now);
	void on_retransmit_timeout(std::uint32_t now);
	void on_persist_timeout();

	[[nodiscard]] bool is_synchronized() const;
	[[nodiscard]] SequenceNumber data_start() const;	// the sequence number of the send ring's first byte
	[[nodiscard]] SequenceNumber data_end() const;
	[[nodiscard]] bool is_fin_sent() const;
	[[nodiscard]] bool is_fin_acknowledged() const;
	[[nodiscard]] std::uint32_t in_flight() const;
	[[nodiscard]] std::uint32_t receive_window() const;	// what was advertised and is still open
	[[nodiscard]] std::uint32_t most_to_advertise() const;	// the receive ring's room, as far as a window can say it
	[[nodiscard]] std::uint32_t window_to_advertise();
	[[nodiscard]] Header header_of(Flags flags, SequenceNumber sequence);
	[[nodiscard]] std::optional<Outgoing> choose_segment(std::uint32_t now);
	[[nodiscard]] std::optional<Outgoing> next_data_segment(std::uint32_t now);

	TcpSettings settings_;
	State state_ = State::CLOSED;
	Ending ending_ = Ending::NONE;
	Events events_;
	Endpoint local_;
	Endpoint remote_;
	Statistics statistics_;

	// sending (RFC 9293's SND.*)
	SequenceNumber initial_send_;		// ISS
	SequenceNumber unacknowledged_;		// SND.UNA
	SequenceNumber next_send_;		// SND.NXT (goes back to SND.UNA when the timer expires)
	SequenceNumber highest_sent_;		// the highest SND.NXT so far
	std::uint32_t send_window_ = 0;		// SND.WND, the peer's window
	std::uint32_t largest_send_window_ = 0;
	// window scaling, if both SYNs had the option (else 0): how far the
	// windows the peer, and this side, writes are shifted
	std::uint8_t send_scale_ = 0;
	std::uint8_t receive_scale_ = 0;
	bool offers_scale_ = true;	// in this side's SYN: not in an answer to one without
	SequenceNumber window_update_sequence_;	// SND.WL1
	SequenceNumber window_update_acknowledgement_;	// SND.WL2
	ByteRing send_ring_;
	bool is_fin_queued_ = false;		// the application closed: a FIN after the data
	SequenceNumber fin_sequence_;		// the FIN's, once queued
	std::uint32_t send_mss_ = 0;
	std::uint32_t congestion_window_ = 0;	// cwnd, bytes
	std::uint32_t slow_start_threshold_ = 0;	// ssthresh
	std::uint32_t duplicate_acks_ = 0;
	bool is_in_fast_recovery_ = false;
	SequenceNumber recovery_point_;		// highest_sent_ when fast retransmit last started
	bool has_recovery_point_ = false;	// until SND.UNA passes it: no second fast retransmit
	bool must_retransmit_ = false;		// one segment from SND.UNA (fast retransmit)
	bool must_probe_ = false;		// a zero-window probe
	bool must_override_window_ = false;	// the persist timer ran out on a small window: send what fits

	// timers
	RtoEstimator rto_{{}};
	std::optional<std::uint32_t> retransmit_deadline_;
	std::uint32_t retransmissions_ = 0;	// in a row, for the same SND.UNA
	std::optional<std::uint32_t> first_retransmission_;	// when, for retransmit_timeout
	bool is_timing_ = false;		// a round-trip measurement runs (Karn: only on new data)
	SequenceNumber timed_sequence_;
	std::uint32_t timed_at_ = 0;
	std::optional<std::uint32_t> persist_deadline_;
	std::uint32_t persist_interval_ = 0;
	std::optional<std::uint32_t> closing_deadline_;	// TIME-WAIT's 2MSL, or FIN-WAIT-2's wait for the FIN
	std::uint32_t opened_at_ = 0;
	bool must_send_syn_ = false;
	bool is_syn_retransmitted_ = false;

	// receiving (RCV.*)
	SequenceNumber next_receive_;		// RCV.NXT
	SequenceNumber advertised_edge_;	// RCV.NXT + RCV.WND as last advertised
	ByteRing receive_ring_;
	std::uint32_t receive_most_ = 0;	// how large receive_ring_ may grow
	bool has_fin_ = false;
	// what came after a gap, in the receive ring's free room: [start, end),
	// in order, apart from each other
	struct Piece {
		SequenceNumber start;
		SequenceNumber end;
	};
	static constexpr std::uint32_t MAX_PIECES = 32;
	std::array<Piece, MAX_PIECES> pieces_{};
	std::uint32_t piece_count_ = 0;
	std::optional<SequenceNumber> early_fin_;	// the FIN after a gap: its sequence number
	std::uint32_t unacknowledged_segments_ = 0;
	bool must_acknowledge_ = false;		// a combined ACK (or a window update) at the next output

	// immediate ACKs, each with the RCV.NXT of its moment (duplicate ACKs stay duplicates)
	static constexpr std::uint32_t MAX_IMMEDIATE_ACKS = 8;
	std::array<SequenceNumber, MAX_IMMEDIATE_ACKS> immediate_acks_{};
	std::uint32_t immediate_ack_count_ = 0;
	std::optional<Header> reset_;		// a reset to send (abort, a reply)
};

// The reset that answers a segment no connection takes (RFC 9293 §3.10.7.1),
// nothing if it is a reset itself
[[nodiscard]] std::optional<Header> reset_for(const Segment &segment);

} // namespace netstack::tcp
