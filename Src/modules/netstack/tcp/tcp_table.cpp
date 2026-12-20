// TCP's connections and listeners (see tcp_table.h). Every function here
// runs in a module call, so with interrupts off: the slot locks are taken
// with SpinLock::Hold all the same.
#include "tcp/tcp_table.h"
#include "calls/waiters.h"
#include "ip/checksum.h"
#include "link/ethernet.h"
#include "link/link.h"
#include "transmit.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <new>
#include <optional>
#include <span>

namespace netstack::tcp_table::detail {

constexpr std::uint32_t INDEX_BITS = 16;	// TcpTable::MAX_SLOTS
constexpr std::uint32_t INDEX_MASK = (1u << INDEX_BITS) - 1;
constexpr std::uint32_t GENERATIONS = 1u << (32 - INDEX_BITS);	// the top value would make NONE
constexpr std::uint32_t MIN_BUFFER = 512;
constexpr std::uint32_t MAX_BUFFER = 4 * 1024 * 1024;	// as etc/tcp.conf allows
constexpr std::uint32_t SEQUENCE_TICKS_PER_MS = 250;	// RFC 6528's 4 microsecond clock

constexpr std::uint32_t TCP_START = transmit::PROTOCOL_START;

std::uint32_t next_generation(const std::uint32_t generation)
{
	return (generation + 1) % (GENERATIONS - 1);
}

std::uint32_t number_of(const std::uint32_t index, const std::uint32_t generation)
{
	return generation << INDEX_BITS | index;
}

std::uint32_t index_of(const std::uint32_t number)
{
	return number & INDEX_MASK;
}

std::uint32_t generation_of(const std::uint32_t number)
{
	return number >> INDEX_BITS;
}

bool is_due(const std::uint32_t deadline, const std::uint32_t now)
{
	return static_cast<std::int32_t>(now - deadline) >= 0;
}

// splitmix64's finalizer: every bit of value affects every bit of the result
std::uint64_t mixed(std::uint64_t value)
{
	value = (value ^ (value >> 30)) * 0xBF58476D1CE4E5B9ull;
	value = (value ^ (value >> 27)) * 0x94D049BB133111EBull;
	return value ^ (value >> 31);
}

TcpError error_of(const tcp::Ending ending)
{
	switch (ending) {
	case tcp::Ending::RESET:
		return TcpError::RESET;
	case tcp::Ending::REFUSED:
		return TcpError::REFUSED;
	case tcp::Ending::TIMED_OUT:
		return TcpError::GAVE_UP;
	case tcp::Ending::ABORTED:
		return TcpError::ABORTED;
	case tcp::Ending::NONE:
	case tcp::Ending::CLOSED:
		break;
	}
	return TcpError::NO_CONNECTION;
}

bool is_pure_syn(const tcp::Segment &segment)
{
	return segment.header.flags == tcp::Flags{tcp::Flag::SYN};
}

// Build the frame for a segment in frame (payload from pieces, summed while
// copied); its size, 0 if it can't be written
std::uint32_t build_frame(std::span<std::byte> frame, Interface &interface, const ipv4::Address source,
	const ipv4::Address destination, const tcp::Header &header,
	const std::array<std::span<const std::byte>, 2> &pieces)
{
	const auto header_size = tcp::header_size(header);
	const auto payload_size = static_cast<std::uint32_t>(pieces[0].size() + pieces[1].size());
	const auto size = TCP_START + header_size + payload_size;
	if (size > frame.size()) {
		return 0;
	}
	Checksum payload_sum;
	auto at = frame.subspan(TCP_START + header_size);
	for (const auto piece : pieces) {
		payload_sum.add_copied(at.first(piece.size()), piece);
		at = at.subspan(piece.size());
	}
	const auto whole = frame.first(size);
	if (!tcp::write_header(whole.subspan(TCP_START), header, source, destination, payload_sum)
		|| !transmit::write_ipv4(whole, interface, source, destination, ipv4::Protocol::TCP)) {
		return 0;
	}
	return size;
}

} // namespace netstack::tcp_table::detail

namespace netstack {

void TcpTable::start(const tcp::TcpSettings &settings, const std::uint64_t secret)
{
	settings_ = settings;
	secret_ = secret;
}

bool TcpTable::grow_held()
{
	const auto made = slot_count_.load(std::memory_order_relaxed);
	if (made >= settings_.max_connections || made >= MAX_SLOTS) {
		return false;
	}
	auto *block = new (std::nothrow) Slot[SLOT_BLOCK];
	if (block == nullptr) {
		return false;
	}
	blocks_[made / SLOT_BLOCK] = block;
	slot_count_.store(made + SLOT_BLOCK, std::memory_order_release);
	return true;
}

Connection TcpTable::handle_of(const std::uint32_t index) const
{
	return static_cast<Connection>(netstack::tcp_table::detail::number_of(index, slot_at(index).generation));
}

std::uint32_t TcpTable::buffer_size(const std::uint32_t requested, const std::uint32_t standard) const
{
	namespace detail = netstack::tcp_table::detail;
	const auto size = requested == 0 ? standard : requested;
	return size < detail::MIN_BUFFER ? detail::MIN_BUFFER : size > detail::MAX_BUFFER ? detail::MAX_BUFFER : size;
}

tcp::SequenceNumber TcpTable::initial_sequence(const tcp::Endpoint &local, const tcp::Endpoint &remote,
	const std::uint32_t now) const
{
	namespace detail = netstack::tcp_table::detail;
	// RFC 6528: a clock plus a keyed hash of the four-tuple
	const auto tuple = (std::uint64_t{local.address.value()} << 32 | remote.address.value())
		^ detail::mixed(std::uint64_t{local.port.value} << 16 | remote.port.value);
	const auto hash = detail::mixed(tuple ^ secret_);
	return tcp::SequenceNumber{now * detail::SEQUENCE_TICKS_PER_MS + static_cast<std::uint32_t>(hash ^ (hash >> 32))};
}

// The table lock's part

std::optional<std::uint32_t> TcpTable::find_slot_held(const tcp::Endpoint &local, const tcp::Endpoint &remote) const
{
	for (std::uint32_t i = 0; i < slots_made(); ++i) {
		const auto &slot = slot_at(i);
		if (slot.use == Use::LIVE && slot.local == local && slot.remote == remote) {
			return i;
		}
	}
	return std::nullopt;
}

std::optional<std::uint32_t> TcpTable::find_listener_held(const ipv4::Address address, const tcp::Port port) const
{
	std::optional<std::uint32_t> any;
	for (std::uint32_t i = 0; i < MAX_LISTENERS; ++i) {
		const auto &listener = listeners_[i];
		if (!listener.is_used || listener.port != port) {
			continue;
		}
		if (listener.address == address) {
			return i;	// its own address before any
		}
		if (!listener.address) {
			any = i;
		}
	}
	return any;
}

bool TcpTable::is_port_taken_held(const std::optional<ipv4::Address> address, const tcp::Port port) const
{
	for (const auto &listener : listeners_) {
		if (listener.is_used && listener.port == port && (!address || !listener.address || *listener.address == *address)) {
			return true;
		}
	}
	for (std::uint32_t i = 0; i < slots_made(); ++i) {
		const auto &slot = slot_at(i);
		if (slot.use != Use::FREE && slot.local.port == port && (!address || slot.local.address == *address)) {
			return true;
		}
	}
	return false;
}

std::optional<std::uint32_t> TcpTable::take_slot_held(const tcp::Endpoint &local, const tcp::Endpoint &remote)
{
	namespace detail = netstack::tcp_table::detail;
	std::optional<std::uint32_t> chosen;
	for (std::uint32_t i = 0; i < slots_made() && !chosen; ++i) {
		if (slot_at(i).use == Use::FREE) {
			chosen = i;
		}
	}
	if (const auto first_new = slot_count_.load(std::memory_order_relaxed); !chosen && grow_held()) {
		chosen = first_new;	// the new block's first
	}
	if (!chosen) {
		// every slot there may be is used: the one longest in TIME-WAIT makes room
		for (std::uint32_t i = 0; i < slots_made(); ++i) {
			const auto &slot = slot_at(i);
			if (slot.use == Use::LIVE && slot.is_time_wait
				&& (!chosen || static_cast<std::int32_t>(slot.time_wait_since - slot_at(*chosen).time_wait_since) < 0)) {
				chosen = i;
			}
		}
	}
	if (!chosen) {
		return std::nullopt;
	}
	auto &slot = slot_at(*chosen);
	slot.use = Use::OPENING;
	slot.generation = detail::next_generation(slot.generation);
	slot.local = local;
	slot.remote = remote;
	slot.is_time_wait = false;
	slot.deadline.reset();
	slot.listener = NO_LISTENER;
	slot.is_queued = false;
	return chosen;
}

TcpTable::ListenerEntry *TcpTable::listener_of_held(const Listener listener)
{
	namespace detail = netstack::tcp_table::detail;
	const auto number = static_cast<std::uint32_t>(listener);
	const auto index = detail::index_of(number);
	if (listener == Listener::NONE || index >= MAX_LISTENERS) {
		return nullptr;
	}
	auto &entry = listeners_[index];
	return entry.is_used && entry.generation == detail::generation_of(number) ? &entry : nullptr;
}

void TcpTable::queue_reset_held(Interface &interface, const tcp::Segment &segment)
{
	const auto reset = tcp::reset_for(segment);
	if (!reset || reset_count_ == MAX_PENDING_RESETS) {
		return;
	}
	resets_[reset_count_++] = PendingReset{.interface = &interface, .source = segment.destination.address,
		.destination = segment.source.address, .header = *reset};
}

void TcpTable::note_deadline_held(const std::optional<std::uint32_t> deadline, const std::uint32_t now)
{
	if (deadline && (!earliest_deadline_
		|| static_cast<std::int32_t>(*deadline - now) < static_cast<std::int32_t>(*earliest_deadline_ - now))) {
		earliest_deadline_ = deadline;
	}
}

bool TcpTable::is_current_held(const std::uint32_t index, const std::uint32_t generation) const
{
	return slot_at(index).use == Use::LIVE && slot_at(index).generation == generation;
}

// The slots' part: a slot's lock held

void TcpTable::release_memory(Slot &slot)
{
	delete[] slot.memory;
	slot.memory = nullptr;
	delete[] slot.grown_receive;
	slot.grown_receive = nullptr;
}

void TcpTable::grow_receive(Slot &slot)
{
	if (!slot.connection.wants_larger_receive_ring()) {
		return;
	}
	const auto size = slot.connection.next_receive_ring_size();
	auto *bigger = new (std::nothrow_t{}) std::byte[size];
	if (bigger == nullptr) {
		return;	// it goes on with the ring it has
	}
	slot.connection.grow_receive_ring(std::span{bigger, size});
	delete[] slot.grown_receive;	// the ring before, if it had grown already
	slot.grown_receive = bigger;
}

void TcpTable::after_change(const std::uint32_t index, const std::uint32_t now)
{
	namespace detail = netstack::tcp_table::detail;
	auto &slot = slot_at(index);
	auto &connection = slot.connection;
	const auto events = connection.take_events();
	if (events.has(tcp::Event::ASK_NEIGHBOUR)) {
		slot.must_ask_neighbour = true;
	}
	const qos::SpinLock::Hold hold{lock_};
	if (slot.use != Use::LIVE) {
		return;
	}
	if (slot.listener != NO_LISTENER && !slot.is_queued
		&& (events.has(tcp::Event::CONNECTED) || connection.state() == tcp::State::CLOSED)) {
		auto &listener = listeners_[slot.listener];
		const bool is_listening = listener.is_used && listener.generation == slot.listener_generation;
		if (is_listening) {
			--listener.half_open;
		}
		if (connection.state() != tcp::State::CLOSED) {
			if (is_listening && listener.queue_count < MAX_BACKLOG) {
				listener.queue[(listener.queue_start + listener.queue_count++) % MAX_BACKLOG] = handle_of(index);
				slot.is_queued = true;
				waiters::changed(waiters::of(static_cast<Listener>(detail::number_of(slot.listener, listener.generation))));
			} else {
				connection.abort();	// its listener is gone
				slot.listener = NO_LISTENER;
			}
		} else {
			slot.listener = NO_LISTENER;
		}
	}
	if (!connection.holds_buffers() && slot.memory != nullptr) {
		release_memory(slot);
	}
	const bool is_time_wait = connection.state() == tcp::State::TIME_WAIT;
	if (is_time_wait && !slot.is_time_wait) {
		slot.time_wait_since = now;
	}
	slot.is_time_wait = is_time_wait;
	if (connection.state() == tcp::State::CLOSED && !connection.has_reset_pending() && !slot.is_held) {
		slot.use = Use::FREE;	// done: nobody has its number (a queued one's is skipped by accept)
		slot.deadline.reset();
		slot.listener = NO_LISTENER;
		slot.is_queued = false;
		if (slot.memory != nullptr) {
			release_memory(slot);
		}
		return;
	}
	slot.deadline = connection.deadline(now);
	note_deadline_held(slot.deadline, now);
}

template <typename Action>
bool TcpTable::with_slot(const Connection connection, const Action &action)
{
	namespace detail = netstack::tcp_table::detail;
	const auto number = static_cast<std::uint32_t>(connection);
	const auto index = detail::index_of(number);
	if (connection == Connection::NONE || index >= slots_made()) {
		return false;
	}
	auto &slot = slot_at(index);
	const qos::SpinLock::Hold slot_hold{slot.lock};
	{
		const qos::SpinLock::Hold hold{lock_};
		if (!is_current_held(index, detail::generation_of(number))) {
			return false;
		}
	}
	return action(slot, index);
}

// Listeners

std::expected<Listener, TcpError> TcpTable::listen(const ListenRequest &request)
{
	namespace detail = netstack::tcp_table::detail;
	if (request.port == tcp::Port{0} || request.backlog > MAX_BACKLOG) {
		return std::unexpected(TcpError::BAD_ARGUMENTS);
	}
	const qos::SpinLock::Hold hold{lock_};
	for (const auto &listener : listeners_) {
		if (listener.is_used && listener.port == request.port
			&& (!request.address || !listener.address || *listener.address == *request.address)) {
			return std::unexpected(TcpError::ADDRESS_IN_USE);
		}
	}
	for (std::uint32_t i = 0; i < MAX_LISTENERS; ++i) {
		auto &listener = listeners_[i];
		if (listener.is_used) {
			continue;
		}
		const auto generation = detail::next_generation(listener.generation);
		listener = ListenerEntry{};
		listener.is_used = true;
		listener.generation = generation;
		listener.address = request.address;
		listener.port = request.port;
		listener.backlog = request.backlog == 0 ? settings_.default_backlog : request.backlog;
		listener.send_buffer = buffer_size(request.send_buffer, settings_.send_buffer);
		listener.receive_buffer = buffer_size(request.receive_buffer, settings_.receive_buffer);
		listener.owner = request.owner;
		return static_cast<Listener>(detail::number_of(i, generation));
	}
	return std::unexpected(TcpError::NO_ROOM);
}

bool TcpTable::unlisten(const Listener listener, const std::uint32_t now)
{
	std::array<Connection, MAX_BACKLOG> queued{};
	std::uint32_t count = 0;
	{
		const qos::SpinLock::Hold hold{lock_};
		auto *entry = listener_of_held(listener);
		if (entry == nullptr) {
			return false;
		}
		for (std::uint32_t i = 0; i < entry->queue_count; ++i) {
			queued[count++] = entry->queue[(entry->queue_start + i) % MAX_BACKLOG];
		}
		entry->is_used = false;
		entry->queue_count = 0;
	}
	waiters::changed(waiters::of(listener));	// an accept() waiting on it gives up
	// the finished handshakes nobody accepted are reset; the half-open ones
	// find their listener gone when they finish
	for (std::uint32_t i = 0; i < count; ++i) {
		with_slot(queued[i], [&](Slot &slot, const std::uint32_t index) {
			{
				const qos::SpinLock::Hold hold{lock_};
				slot.is_queued = false;
				slot.listener = NO_LISTENER;
			}
			slot.connection.abort();
			slot.has_output = true;
			after_change(index, now);
			return true;
		});
	}
	return true;
}

bool TcpTable::can_accept(const Listener listener)
{
	const qos::SpinLock::Hold hold{lock_};
	const auto *entry = listener_of_held(listener);
	return entry == nullptr || entry->queue_count != 0;
}

std::expected<std::optional<ConnectionInfo>, TcpError> TcpTable::accept(const Listener listener)
{
	namespace detail = netstack::tcp_table::detail;
	for (;;) {
		Connection taken = Connection::NONE;
		{
			const qos::SpinLock::Hold hold{lock_};
			auto *entry = listener_of_held(listener);
			if (entry == nullptr) {
				return std::unexpected(TcpError::NO_CONNECTION);
			}
			if (entry->queue_count == 0) {
				return std::optional<ConnectionInfo>{};
			}
			taken = entry->queue[entry->queue_start];
			entry->queue_start = (entry->queue_start + 1) % MAX_BACKLOG;
			--entry->queue_count;
			const auto number = static_cast<std::uint32_t>(taken);
			const auto index = detail::index_of(number);
			if (!is_current_held(index, detail::generation_of(number))) {
				continue;	// closed while it waited
			}
			slot_at(index).is_queued = false;
			slot_at(index).listener = NO_LISTENER;
		}
		std::optional<ConnectionInfo> info;
		with_slot(taken, [&](Slot &slot, std::uint32_t) {
			slot.is_held = true;
			info = ConnectionInfo{.connection = taken,
				.local = {{{slot.local.address.octet(0), slot.local.address.octet(1), slot.local.address.octet(2),
					slot.local.address.octet(3)}}, slot.local.port.value},
				.remote = {{{slot.remote.address.octet(0), slot.remote.address.octet(1), slot.remote.address.octet(2),
					slot.remote.address.octet(3)}}, slot.remote.port.value}};
			return true;
		});
		if (info) {
			return info;
		}
	}
}

// Connections

std::expected<ConnectionInfo, TcpError> TcpTable::connect(const ConnectRequest &request, const std::uint32_t now)
{
	auto local = tcp::Endpoint{request.path.source, request.local_port};
	const auto start = local.port == tcp::Port{0} ? port_allocator::random_start() : 0;
	std::uint32_t index = 0;
	{
		const qos::SpinLock::Hold hold{lock_};
		if (local.port == tcp::Port{0}) {
			local.port = tcp::Port{port_allocator::next([&](const std::uint16_t port) {
				return is_port_taken_held(local.address, tcp::Port{port});
			}, slots_made() + MAX_LISTENERS + 1, start)};
			if (local.port == tcp::Port{0}) {
				return std::unexpected(TcpError::NO_ROOM);
			}
		} else if (find_slot_held(local, request.remote)) {
			return std::unexpected(TcpError::ADDRESS_IN_USE);
		}
		const auto taken = take_slot_held(local, request.remote);
		if (!taken) {
			return std::unexpected(TcpError::NO_ROOM);
		}
		index = *taken;
	}
	auto &slot = slot_at(index);
	const auto send_size = buffer_size(request.send_buffer, settings_.send_buffer);
	const auto receive_most = buffer_size(request.receive_buffer, settings_.receive_buffer);
	const auto receive_size = receive_most < FIRST_RECEIVE_RING ? receive_most : FIRST_RECEIVE_RING;
	auto *memory = new (std::nothrow_t{}) std::byte[send_size + receive_size];
	const qos::SpinLock::Hold slot_hold{slot.lock};
	if (memory == nullptr) {
		const qos::SpinLock::Hold hold{lock_};
		slot.use = Use::FREE;
		return std::unexpected(TcpError::NO_ROOM);
	}
	if (slot.memory != nullptr) {
		release_memory(slot);
	}
	slot.memory = memory;
	auto settings = settings_;
	if (request.timeout != 0) {
		settings.connect_timeout = request.timeout;
	}
	slot.connection.connect(settings, local, request.remote, initial_sequence(local, request.remote, now),
		std::span{memory, send_size}, std::span{memory + send_size, receive_size}, now, receive_most);
	slot.path = request.path;
	slot.has_mac = true;
	slot.owner = request.owner;
	slot.is_held = true;
	slot.must_ask_neighbour = false;
	{
		const qos::SpinLock::Hold hold{lock_};
		slot.use = Use::LIVE;
	}
	slot.has_output = true;
	after_change(index, now);
	return ConnectionInfo{.connection = handle_of(index),
		.local = {{{local.address.octet(0), local.address.octet(1), local.address.octet(2), local.address.octet(3)}},
			local.port.value},
		.remote = {{{request.remote.address.octet(0), request.remote.address.octet(1), request.remote.address.octet(2),
			request.remote.address.octet(3)}}, request.remote.port.value}};
}

std::optional<TcpTable::Status> TcpTable::status(const Connection connection)
{
	std::optional<Status> found;
	with_slot(connection, [&](Slot &slot, std::uint32_t) {
		if (!slot.is_held) {
			return false;
		}
		const auto &state = slot.connection;
		found = Status{.state = state.state(), .ending = state.ending(), .readable = state.readable(),
			.writable = state.writable(), .has_peer_closed = state.has_peer_closed(),
			.error = netstack::tcp_table::detail::error_of(state.ending())};
		return true;
	});
	return found;
}

std::expected<std::uint32_t, TcpError> TcpTable::send(const Connection connection, const std::span<const std::byte> data,
	const std::uint32_t now)
{
	std::expected<std::uint32_t, TcpError> result = std::unexpected(TcpError::NO_CONNECTION);
	with_slot(connection, [&](Slot &slot, const std::uint32_t index) {
		if (!slot.is_held) {
			return false;
		}
		auto &state = slot.connection;
		if (state.state() == tcp::State::CLOSED) {
			result = std::unexpected(netstack::tcp_table::detail::error_of(state.ending()));
			return true;
		}
		result = state.send(data);
		if (*result > 0) {
			slot.has_output = true;
			after_change(index, now);
		}
		return true;
	});
	return result;
}

std::expected<std::uint32_t, TcpError> TcpTable::receive(const Connection connection, const std::span<std::byte> out,
	const std::uint32_t now)
{
	std::expected<std::uint32_t, TcpError> result = std::unexpected(TcpError::NO_CONNECTION);
	with_slot(connection, [&](Slot &slot, const std::uint32_t index) {
		if (!slot.is_held) {
			return false;
		}
		auto &state = slot.connection;
		if (state.state() == tcp::State::CLOSED && state.readable() == 0) {
			result = std::unexpected(netstack::tcp_table::detail::error_of(state.ending()));
			return true;
		}
		result = state.receive(out);
		if (*result > 0) {
			slot.has_output = true;	// maybe a window update
			after_change(index, now);
		}
		return true;
	});
	return result;
}

bool TcpTable::close(const Connection connection, const std::uint32_t now)
{
	return with_slot(connection, [&](Slot &slot, const std::uint32_t index) {
		if (!slot.is_held) {
			return false;
		}
		slot.connection.close();
		slot.is_held = false;
		slot.has_output = true;
		after_change(index, now);
		waiters::changed(waiters::of(connection));	// another flow waiting on it gives up
		return true;
	});
}

bool TcpTable::abort(const Connection connection, const std::uint32_t now)
{
	return with_slot(connection, [&](Slot &slot, const std::uint32_t index) {
		if (!slot.is_held) {
			return false;
		}
		slot.connection.abort();
		slot.is_held = false;
		slot.has_output = true;
		after_change(index, now);
		waiters::changed(waiters::of(connection));	// another flow waiting on it gives up
		return true;
	});
}

void TcpTable::abort_owned_by(const std::uint32_t owner, const std::uint32_t now)
{
	namespace detail = netstack::tcp_table::detail;
	std::array<Listener, MAX_LISTENERS> owned{};
	std::uint32_t count = 0;
	{
		const qos::SpinLock::Hold hold{lock_};
		for (std::uint32_t i = 0; i < MAX_LISTENERS; ++i) {
			if (listeners_[i].is_used && listeners_[i].owner == owner) {
				owned[count++] = static_cast<Listener>(detail::number_of(i, listeners_[i].generation));
			}
		}
	}
	for (std::uint32_t i = 0; i < count; ++i) {
		unlisten(owned[i], now);
	}
	for (std::uint32_t i = 0; i < slots_made(); ++i) {
		auto &slot = slot_at(i);
		const qos::SpinLock::Hold slot_hold{slot.lock};
		bool is_live = false;
		{
			const qos::SpinLock::Hold hold{lock_};
			is_live = slot.use == Use::LIVE;
		}
		if (is_live && slot.is_held && slot.owner == owner) {
			slot.connection.abort();
			slot.is_held = false;
			slot.has_output = true;
			after_change(i, now);
		}
	}
}

// The stack's side

void TcpTable::receive(Interface &interface, const tcp::Segment &segment, const std::uint32_t now)
{
	namespace detail = netstack::tcp_table::detail;
	std::optional<std::uint32_t> index;
	std::uint32_t generation = 0;
	{
		const qos::SpinLock::Hold hold{lock_};
		index = find_slot_held(segment.destination, segment.source);
		if (index) {
			generation = slot_at(*index).generation;
		}
	}
	if (index) {
		auto &slot = slot_at(*index);
		const qos::SpinLock::Hold slot_hold{slot.lock};
		bool is_current = false;
		{
			const qos::SpinLock::Hold hold{lock_};
			is_current = is_current_held(*index, generation);
			if (is_current && slot.connection.accepts_new_syn(segment)) {
				slot.use = Use::FREE;	// a new connection ends this one's TIME-WAIT
				is_current = false;
				index.reset();
			}
		}
		if (is_current) {
			slot.connection.on_segment(segment, now);
			grow_receive(slot);
			slot.has_output = true;
			after_change(*index, now);
			waiters::changed(waiters::of(handle_of(*index)));
			return;
		}
		if (index) {
			return;	// gone meanwhile
		}
	}
	std::optional<std::uint32_t> listener;
	{
		const qos::SpinLock::Hold hold{lock_};
		listener = find_listener_held(segment.destination.address, segment.destination.port);
		if (!listener || !detail::is_pure_syn(segment)) {
			queue_reset_held(interface, segment);
			return;
		}
	}
	open_passive(interface, segment, *listener, now);
}

void TcpTable::open_passive(Interface &interface, const tcp::Segment &syn, const std::uint32_t listener_index,
	const std::uint32_t now)
{
	std::uint32_t index = 0;
	std::uint32_t send_size = 0;
	std::uint32_t receive_size = 0;
	std::uint32_t receive_most = 0;
	std::uint32_t owner = 0;
	{
		const qos::SpinLock::Hold hold{lock_};
		auto &listener = listeners_[listener_index];
		if (!listener.is_used || listener.half_open + listener.queue_count >= listener.backlog) {
			return;	// the backlog is full: the client tries again
		}
		const auto taken = take_slot_held(syn.destination, syn.source);
		if (!taken) {
			queue_reset_held(interface, syn);
			return;
		}
		index = *taken;
		++listener.half_open;
		slot_at(index).listener = listener_index;
		slot_at(index).listener_generation = listener.generation;
		send_size = listener.send_buffer;
		receive_most = listener.receive_buffer;
		receive_size = receive_most < FIRST_RECEIVE_RING ? receive_most : FIRST_RECEIVE_RING;
		owner = listener.owner;
	}
	auto &slot = slot_at(index);
	auto *memory = new (std::nothrow_t{}) std::byte[send_size + receive_size];
	const qos::SpinLock::Hold slot_hold{slot.lock};
	if (memory == nullptr) {
		const qos::SpinLock::Hold hold{lock_};
		--listeners_[listener_index].half_open;
		slot.use = Use::FREE;
		return;
	}
	if (slot.memory != nullptr) {
		release_memory(slot);
	}
	slot.memory = memory;
	slot.connection.accept(settings_, syn, initial_sequence(syn.destination, syn.source, now),
		std::span{memory, send_size}, std::span{memory + send_size, receive_size}, now, receive_most);
	const auto next_hop = interface.next_hop(syn.source.address).value_or(syn.source.address);
	slot.path = Path{.interface = &interface, .source = syn.destination.address, .next_hop = next_hop};
	const auto mac = link::known_neighbour(interface, next_hop);	// learned from the SYN's own frame, usually
	slot.has_mac = mac.has_value();
	if (mac) {
		slot.path.mac = *mac;
	}
	slot.owner = owner;
	slot.is_held = false;
	slot.must_ask_neighbour = false;
	{
		const qos::SpinLock::Hold hold{lock_};
		slot.use = Use::LIVE;
	}
	slot.has_output = true;
	after_change(index, now);
}

bool TcpTable::flush_slot(const std::uint32_t index, const std::uint32_t now)
{
	namespace detail = netstack::tcp_table::detail;
	auto &slot = slot_at(index);
	for (;;) {
		std::array<std::byte, qos::net::MAX_FRAME> frame;
		std::uint32_t size = 0;
		Interface *interface = nullptr;
		ipv4::Address next_hop;
		std::optional<qos::net::MacAddress> mac;
		bool must_ask = false;
		bool has_segment = false;
		{
			const qos::SpinLock::Hold slot_hold{slot.lock};
			{
				const qos::SpinLock::Hold hold{lock_};
				if (slot.use != Use::LIVE) {
					return false;
				}
			}
			interface = slot.path.interface;
			next_hop = slot.path.next_hop;
			if (slot.must_ask_neighbour) {
				slot.must_ask_neighbour = false;
				slot.has_mac = false;
				must_ask = true;
			}
			const auto out = slot.connection.next_segment(now);
			if (out) {
				has_segment = true;
				if (const auto known = link::known_neighbour(*interface, next_hop)) {
					slot.path.mac = *known;
					slot.has_mac = true;
				}
				if (slot.has_mac) {
					mac = slot.path.mac;
				} else {
					must_ask = true;
				}
				size = detail::build_frame(frame, *interface, slot.path.source, slot.remote.address, out->header,
					slot.connection.send_ring().pieces(out->data_offset, out->data_length));
			}
			after_change(index, now);
		}
		if (must_ask) {
			link::ask_neighbour(*interface, next_hop);
		}
		if (!has_segment) {
			return true;
		}
		if (mac && size != 0) {
			(void)link::send_ipv4_to(*interface, std::span{frame}.first(size), *mac);	// refused: as if lost
		}
	}
}

void TcpTable::flush_resets()
{
	namespace detail = netstack::tcp_table::detail;
	std::array<PendingReset, MAX_PENDING_RESETS> pending;
	std::uint32_t count = 0;
	{
		const qos::SpinLock::Hold hold{lock_};
		count = reset_count_;
		for (std::uint32_t i = 0; i < count; ++i) {
			pending[i] = resets_[i];
		}
		reset_count_ = 0;
	}
	for (std::uint32_t i = 0; i < count; ++i) {
		auto &reset = pending[i];
		auto &interface = *reset.interface;
		const auto next_hop = interface.next_hop(reset.destination);
		const auto mac = next_hop ? link::known_neighbour(interface, *next_hop) : std::nullopt;
		if (!mac) {
			continue;	// no ARP for a reset
		}
		std::array<std::byte, ethernet::HEADER_SIZE + ipv4::HEADER_SIZE + tcp::MAX_HEADER_SIZE> frame;
		const auto size = detail::build_frame(frame, interface, reset.source, reset.destination, reset.header, {});
		if (size != 0) {
			(void)link::send_ipv4_to(interface, std::span{frame}.first(size), *mac);
		}
	}
}

void TcpTable::flush(const std::uint32_t now)
{
	for (std::uint32_t i = 0; i < slots_made(); ++i) {
		auto &slot = slot_at(i);
		if (!slot.has_output.load() || !slot.flush_lock.try_lock()) {
			continue;	// nothing, or another processor sends its segments
		}
		slot.has_output = false;
		flush_slot(i, now);
		slot.flush_lock.unlock();
	}
	flush_resets();
}

void TcpTable::run_timers(const std::uint32_t now)
{
	namespace detail = netstack::tcp_table::detail;
	{
		const qos::SpinLock::Hold hold{lock_};
		if (!earliest_deadline_ || !detail::is_due(*earliest_deadline_, now)) {
			return;
		}
		earliest_deadline_.reset();
	}
	for (std::uint32_t i = 0; i < slots_made(); ++i) {
		auto &slot = slot_at(i);
		const qos::SpinLock::Hold slot_hold{slot.lock};
		{
			const qos::SpinLock::Hold hold{lock_};
			if (slot.use != Use::LIVE) {
				continue;
			}
		}
		const auto deadline = slot.connection.deadline(now);
		const bool is_due = deadline && detail::is_due(*deadline, now);
		if (is_due) {
			slot.connection.on_time(now);
			slot.has_output = true;
		}
		after_change(i, now);
		if (is_due) {
			waiters::changed(waiters::of(handle_of(i)));	// sent again, or given up
		}
	}
}

} // namespace netstack
