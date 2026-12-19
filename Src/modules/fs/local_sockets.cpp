// Local sockets (see local_sockets.h)
#include "local_sockets.h"

#include "qos/memory.h"
#include "qos/spinlock.h"
#include "qos/modules/events.h"
#include "qos/modules/programs.h"
#include "qos/modules/threads.h"
#include "qos/modules/uptime.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <new>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fs::local_sockets::detail {

// A handle's number: its generation, its entry and (a stream's) its side
constexpr std::uint32_t INDEX_BITS = 20;
constexpr std::uint32_t INDEX_MASK = (1u << INDEX_BITS) - 1;
constexpr std::uint32_t GENERATION_SHIFT = INDEX_BITS + 1;
constexpr std::uint32_t GENERATIONS = (1u << (32 - GENERATION_SHIFT)) - 1;	// the top one would make NONE
constexpr std::uint32_t CLIENT = 0;	// the side that connected
constexpr std::uint32_t SERVER = 1;	// the side accept gave
constexpr std::uint32_t NOT_WAITING = 0xFFFFFFFF;	// Connection::listener once accepted

// A thing passed, on its way: it rides on the byte after at bytes received
struct InFlight {
	std::uint32_t at;
	Passed thing;
};

// The bytes on their way to one side, and the things passed with them
struct Ring {
	char *bytes;
	std::uint32_t first;
	std::uint32_t used;
	std::uint32_t taken;	// bytes received so far (wrapping): what InFlight::at counts
	std::vector<InFlight> passed;	// oldest first
};

// A stream between two sides; kept once made, its rings with it, for the
// next one (nothing is freed under the lock)
struct Connection {
	bool is_used;
	std::uint32_t generation;
	Ring rings[2];			// [side]: what that side receives
	std::uint32_t holders[2];	// how often each side is held, by all programs together
	bool is_closed[2];		// the side was let go of (or will never be accepted)
	std::uint32_t listener;		// its index while it waits to be accepted, else NOT_WAITING
	std::uint32_t listener_generation;
	std::uint64_t arrival;		// accept takes the oldest first
	std::uint32_t client_program;
	std::uint32_t client_group;
};

struct ListenerEntry {
	bool is_used;
	std::uint32_t generation;
	std::uint32_t holders;
	std::string name;
};

enum class What : std::uint8_t {
	STREAM,
	LISTENER,
};

// How often program holds a handle (a copy of a program holds its original's)
struct Held {
	std::uint32_t program;
	What what;
	std::uint32_t number;
	std::uint32_t count;
};

// A flow waiting in wait() on a handle
struct Waiting {
	std::uint32_t program;
	std::uint32_t thread;
	What what;
	std::uint32_t number;
};

constinit qos::SpinLock lock;	// everything below
std::vector<Connection *> connections;
std::vector<ListenerEntry *> listeners;
std::vector<Held> holds;
std::vector<Waiting> waiting;
std::uint64_t arrivals = 0;
std::uint32_t ended_mailbox = events::NONE;	// programs::TOPIC

// Room in table for more entries than it has now, made without the lock
// (the old storage goes after it); the caller still checks under the lock,
// since another flow may have taken it meanwhile
template <typename T>
void make_room(std::vector<T> &table, const std::size_t more)
{
	for (;;) {
		std::size_t needed = 0;
		{
			const qos::SpinLock::Hold hold{lock};
			needed = table.size() + more;
			if (table.capacity() >= needed) {
				return;
			}
		}
		std::vector<T> bigger;
		bigger.reserve(needed * 2);
		const qos::SpinLock::Hold hold{lock};
		if (table.capacity() < needed && table.size() <= bigger.capacity()) {
			bigger.assign(table.begin(), table.end());	// in its room: nothing allocated
			table.swap(bigger);
		}
	}	// bigger, now the old storage, goes here
}

template <typename T>
bool has_room(const std::vector<T> &table, const std::size_t more)
{
	return table.capacity() - table.size() >= more;
}

// All below: the lock is held

std::uint32_t stream_number(const std::uint32_t index, const std::uint32_t generation, const std::uint32_t side)
{
	return generation << GENERATION_SHIFT | index << 1 | side;
}

std::uint32_t listener_number(const std::uint32_t index, const std::uint32_t generation)
{
	return generation << GENERATION_SHIFT | index;
}

std::uint32_t next_generation(const std::uint32_t generation)
{
	return (generation + 1) % GENERATIONS;
}

// The stream a number names, and its side; nullptr if none (any more)
Connection *connection_of(const std::uint32_t number, std::uint32_t &side)
{
	const auto index = number >> 1 & INDEX_MASK;
	if (index >= connections.size()) {
		return nullptr;
	}
	auto *const connection = connections[index];
	side = number & 1;
	return connection->is_used && connection->generation == number >> GENERATION_SHIFT ? connection : nullptr;
}

ListenerEntry *listener_of(const std::uint32_t number)
{
	const auto index = number & INDEX_MASK;
	if (index >= listeners.size() || (number >> INDEX_BITS & 1) != 0) {
		return nullptr;
	}
	auto *const listener = listeners[index];
	return listener->is_used && listener->generation == number >> GENERATION_SHIFT ? listener : nullptr;
}

Held *held(const std::uint32_t program, const What what, const std::uint32_t number)
{
	const auto found = std::ranges::find_if(holds, [&](const Held &entry) {
		return entry.program == program && entry.what == what && entry.number == number;
	});
	return found != holds.end() ? &*found : nullptr;
}

// What still fits into ring: its bytes and its passed things share the room
std::uint32_t room_in(const Ring &ring)
{
	return SOCKET_BUFFER - ring.used - static_cast<std::uint32_t>(ring.passed.size()) * PASSED_ROOM;
}

void wake(const What what, const std::uint32_t number)
{
	for (const auto &entry : waiting) {
		if (entry.what == what && entry.number == number) {
			static_cast<void>(threads::wake(entry.program, entry.thread));
		}
	}
}

void drop_passed(Ring &ring);

// One side of a stream let go of for good: the other side sees the end,
// what was passed to it is let go of; with both gone the entry is free for
// the next stream
void close_side(Connection &connection, const std::uint32_t index, const std::uint32_t side)
{
	if (connection.is_closed[side]) {
		return;
	}
	connection.is_closed[side] = true;
	drop_passed(connection.rings[side]);
	wake(What::STREAM, stream_number(index, connection.generation, 1 - side));
	wake(What::STREAM, stream_number(index, connection.generation, side));
	if (connection.is_closed[CLIENT] && connection.is_closed[SERVER]) {
		connection.is_used = false;
		connection.listener = NOT_WAITING;
		connection.generation = next_generation(connection.generation);
	}
}

// A listener let go of for good: the streams still waiting for it end
void close_listener(ListenerEntry &listener, const std::uint32_t index)
{
	listener.is_used = false;
	for (std::uint32_t i = 0; i < connections.size(); ++i) {
		auto &connection = *connections[i];
		if (connection.is_used && connection.listener == index && connection.listener_generation == listener.generation) {
			connection.listener = NOT_WAITING;
			close_side(connection, i, SERVER);
		}
	}
	wake(What::LISTENER, listener_number(index, listener.generation));
	listener.generation = next_generation(listener.generation);
}

// count of a stream's or listener's holders gone
void let_go(const What what, const std::uint32_t number, const std::uint32_t count)
{
	if (what == What::STREAM) {
		std::uint32_t side = 0;
		if (auto *const connection = connection_of(number, side)) {
			connection->holders[side] -= count;
			if (connection->holders[side] == 0) {
				close_side(*connection, number >> 1 & INDEX_MASK, side);
			}
		}
	} else if (auto *const listener = listener_of(number)) {
		listener->holders -= count;
		if (listener->holders == 0) {
			close_listener(*listener, number & INDEX_MASK);
		}
	}
}

// count of entry's holds given back
void release(Held &entry, const std::uint32_t count)
{
	entry.count -= count;
	let_go(entry.what, entry.number, count);
}

// A thing on its way that won't arrive: a stream or listener loses the
// hold it had on its way (a memory token is no reference)
void let_go_in_flight(const Passed &thing)
{
	if (thing.kind == PassedKind::STREAM) {
		let_go(What::STREAM, thing.number, 1);
	} else if (thing.kind == PassedKind::LISTENER) {
		let_go(What::LISTENER, thing.number, 1);
	}
}

// Taken out one at a time: letting go may close other streams, whose
// passed things go the same way (never this ring's: a stream doesn't pass
// over its own connection)
void drop_passed(Ring &ring)
{
	while (!ring.passed.empty()) {
		const auto entry = ring.passed.front();
		ring.passed.erase(ring.passed.begin());
		let_go_in_flight(entry.thing);
	}
}

// Whether program may pass thing over the stream with entry index
bool is_passable(const std::uint32_t program, const Passed &thing, const std::uint32_t index)
{
	std::uint32_t side = 0;
	switch (thing.kind) {
	case PassedKind::MEMORY:
		return true;
	case PassedKind::STREAM:
		return connection_of(thing.number, side) != nullptr && (thing.number >> 1 & INDEX_MASK) != index
			&& held(program, What::STREAM, thing.number) != nullptr;
	case PassedKind::LISTENER:
		return listener_of(thing.number) != nullptr && held(program, What::LISTENER, thing.number) != nullptr;
	}
	return false;
}

// One hold more for program (a passed stream or listener arrived: the hold
// it had on its way becomes program's); holds has room for one
void hold_arrived(const std::uint32_t program, const What what, const std::uint32_t number)
{
	if (auto *const entry = held(program, what, number)) {
		++entry->count;
	} else {
		holds.push_back({program, what, number, 1});
	}
}

void erase_released()
{
	std::erase_if(holds, [](const Held &entry) { return entry.count == 0; });
}

// What thing has of what it asks for now (all of it if it isn't program's)
std::uint32_t ready_events(const std::uint32_t program, const ::sockets::WaitFor &thing)
{
	if (thing.kind == ::sockets::Kind::STREAM) {
		std::uint32_t side = 0;
		const auto *const connection = connection_of(thing.handle, side);
		if (connection == nullptr || held(program, What::STREAM, thing.handle) == nullptr) {
			return thing.events;
		}
		const bool is_ended = connection->is_closed[1 - side];
		const bool is_readable = connection->rings[side].used != 0 || is_ended;
		const bool is_writable = room_in(connection->rings[1 - side]) != 0 || is_ended;
		return ((is_readable ? ::sockets::READABLE : 0) | (is_writable ? ::sockets::WRITABLE : 0)) & thing.events;
	}
	if (thing.kind == ::sockets::Kind::LISTENER) {
		const auto *const listener = listener_of(thing.handle);
		if (listener == nullptr || held(program, What::LISTENER, thing.handle) == nullptr) {
			return thing.events;
		}
		const auto index = thing.handle & INDEX_MASK;
		const bool is_waiting = std::ranges::any_of(connections, [&](const Connection *const connection) {
			return connection->is_used && connection->listener == index && connection->listener_generation == listener->generation;
		});
		return (is_waiting ? ::sockets::READABLE : 0) & thing.events;
	}
	return thing.events;	// no datagrams here
}

std::uint32_t look(const std::uint32_t program, const std::span<::sockets::WaitFor> things)
{
	std::uint32_t count = 0;
	for (auto &thing : things) {
		thing.ready = ready_events(program, thing);
		count += thing.ready != 0 ? 1 : 0;
	}
	return count;
}

// Everything program held, given back (it ended)
void forget(const std::uint32_t program)
{
	const qos::SpinLock::Hold hold{lock};
	for (auto &entry : holds) {
		if (entry.program == program) {
			release(entry, entry.count);
		}
	}
	erase_released();
}

// The boot processor's background work: ended programs' handles go back.
// It takes the lock as the others do: no flow holding it waits for the
// boot processor (nothing is allocated under it, waking doesn't wait).
void on_background(std::uintptr_t)
{
	events::Event event{};
	while (events::receive(ended_mailbox, event)) {
		if (event.kind == programs::ENDED) {
			forget(event.key);
		}
	}
}

} // namespace fs::local_sockets::detail

namespace fs::local_sockets {

bool start()
{
	namespace detail = fs::local_sockets::detail;
	detail::ended_mailbox = events::new_mailbox();
	return detail::ended_mailbox != events::NONE
		&& events::subscribe(detail::ended_mailbox, events::find_topic(programs::TOPIC), events::ANY) != events::NONE
		&& uptime::in_background(detail::on_background, 0);
}

std::uint32_t listen(const std::uint32_t program, const std::string_view name, ::sockets::Listener &listener)
{
	namespace detail = fs::local_sockets::detail;
	if (name.empty()) {
		return static_cast<std::uint32_t>(SocketError::BAD_NAME) + 1;
	}
	std::string own_name{name};	// outside the lock; the entry's old name comes back in it
	auto *fresh = new (std::nothrow) detail::ListenerEntry{};
	if (fresh == nullptr) {
		return static_cast<std::uint32_t>(SocketError::NO_MEMORY) + 1;
	}
	std::uint32_t result = 0;
	for (;;) {
		detail::make_room(detail::listeners, 1);
		detail::make_room(detail::holds, 1);
		const qos::SpinLock::Hold hold{detail::lock};
		if (std::ranges::any_of(detail::listeners, [&](const detail::ListenerEntry *const entry) {
			return entry->is_used && entry->name == name;
		})) {
			result = static_cast<std::uint32_t>(SocketError::NAME_TAKEN) + 1;
			break;
		}
		const auto free = std::ranges::find_if(detail::listeners, [](const detail::ListenerEntry *const entry) {
			return !entry->is_used;
		});
		if (!detail::has_room(detail::holds, 1) || (free == detail::listeners.end() && !detail::has_room(detail::listeners, 1))) {
			continue;	// taken meanwhile
		}
		auto *const entry = free != detail::listeners.end() ? *free : fresh;
		if (entry == fresh) {
			detail::listeners.push_back(fresh);
			fresh = nullptr;
		}
		const auto index = static_cast<std::uint32_t>(std::ranges::find(detail::listeners, entry) - detail::listeners.begin());
		entry->is_used = true;
		entry->holders = 1;
		entry->name.swap(own_name);
		const auto number = detail::listener_number(index, entry->generation);
		detail::holds.push_back({program, detail::What::LISTENER, number, 1});
		listener = static_cast<::sockets::Listener>(number);
		break;
	}
	delete fresh;
	return result;
}

std::uint32_t open(const std::uint32_t program, const std::string_view name, ::sockets::Stream &stream)
{
	namespace detail = fs::local_sockets::detail;
	const auto group = programs::group(program);
	detail::Connection *fresh = nullptr;	// made only when no entry is free
	std::uint32_t result = 0;
	for (;;) {
		detail::make_room(detail::connections, 1);
		detail::make_room(detail::holds, 1);
		bool is_fresh_needed = false;
		{
			const qos::SpinLock::Hold hold{detail::lock};
			const auto listener = std::ranges::find_if(detail::listeners, [&](const detail::ListenerEntry *const entry) {
				return entry->is_used && entry->name == name;
			});
			if (listener == detail::listeners.end()) {
				result = static_cast<std::uint32_t>(SocketError::NO_LISTENER) + 1;
				break;
			}
			const auto free = std::ranges::find_if(detail::connections, [](const detail::Connection *const entry) {
				return !entry->is_used;
			});
			if (free == detail::connections.end() && fresh == nullptr) {
				is_fresh_needed = true;
			} else if (detail::has_room(detail::holds, 1) && (free != detail::connections.end() || detail::has_room(detail::connections, 1))) {
				auto *const connection = free != detail::connections.end() ? *free : fresh;
				if (connection == fresh) {
					detail::connections.push_back(fresh);
					fresh = nullptr;
				}
				const auto index = static_cast<std::uint32_t>(std::ranges::find(detail::connections, connection) - detail::connections.begin());
				const auto listener_index = static_cast<std::uint32_t>(listener - detail::listeners.begin());
				for (auto &ring : connection->rings) {
					ring.first = 0;
					ring.used = 0;
					ring.taken = 0;	// passed is empty: dropped when its side closed
				}
				connection->is_used = true;
				connection->holders[detail::CLIENT] = 1;
				connection->holders[detail::SERVER] = 0;
				connection->is_closed[detail::CLIENT] = false;
				connection->is_closed[detail::SERVER] = false;
				connection->listener = listener_index;
				connection->listener_generation = (*listener)->generation;
				connection->arrival = ++detail::arrivals;
				connection->client_program = program;
				connection->client_group = group;
				const auto number = detail::stream_number(index, connection->generation, detail::CLIENT);
				detail::holds.push_back({program, detail::What::STREAM, number, 1});
				detail::wake(detail::What::LISTENER, detail::listener_number(listener_index, (*listener)->generation));
				stream = static_cast<::sockets::Stream>(number);
				break;
			}
		}
		if (is_fresh_needed) {
			fresh = new (std::nothrow) detail::Connection{};
			auto *const to_client = fresh == nullptr ? nullptr : new (std::nothrow) char[SOCKET_BUFFER];
			auto *const to_server = to_client == nullptr ? nullptr : new (std::nothrow) char[SOCKET_BUFFER];
			if (to_server == nullptr) {
				delete[] to_client;
				delete fresh;
				return static_cast<std::uint32_t>(SocketError::NO_MEMORY) + 1;
			}
			fresh->rings[detail::CLIENT].bytes = to_client;
			fresh->rings[detail::SERVER].bytes = to_server;
			fresh->listener = detail::NOT_WAITING;
		}
	}
	if (fresh != nullptr) {
		delete[] fresh->rings[detail::CLIENT].bytes;
		delete[] fresh->rings[detail::SERVER].bytes;
		delete fresh;
	}
	return result;
}

std::uint32_t accept(const std::uint32_t program, const ::sockets::Listener listener, Accepted &accepted)
{
	namespace detail = fs::local_sockets::detail;
	const auto number = static_cast<std::uint32_t>(listener);
	for (;;) {
		detail::make_room(detail::holds, 1);
		const qos::SpinLock::Hold hold{detail::lock};
		const auto *const entry = detail::listener_of(number);
		if (entry == nullptr || detail::held(program, detail::What::LISTENER, number) == nullptr) {
			return static_cast<std::uint32_t>(SocketError::NOT_YOURS) + 1;
		}
		const auto index = number & detail::INDEX_MASK;
		detail::Connection *oldest = nullptr;
		std::uint32_t oldest_index = 0;
		for (std::uint32_t i = 0; i < detail::connections.size(); ++i) {
			auto *const connection = detail::connections[i];
			if (connection->is_used && connection->listener == index && connection->listener_generation == entry->generation
				&& (oldest == nullptr || connection->arrival < oldest->arrival)) {
				oldest = connection;
				oldest_index = i;
			}
		}
		if (oldest == nullptr) {
			return NOT_YET;
		}
		if (!detail::has_room(detail::holds, 1)) {
			continue;
		}
		oldest->listener = detail::NOT_WAITING;
		oldest->holders[detail::SERVER] = 1;
		const auto stream = detail::stream_number(oldest_index, oldest->generation, detail::SERVER);
		detail::holds.push_back({program, detail::What::STREAM, stream, 1});
		accepted = Accepted{static_cast<::sockets::Stream>(stream), oldest->client_program, oldest->client_group};
		return 0;
	}
}

std::uint32_t send(const std::uint32_t program, const ::sockets::Stream stream, const std::span<const std::byte> data,
	const std::span<const Passed> passed)
{
	namespace detail = fs::local_sockets::detail;
	const auto number = static_cast<std::uint32_t>(stream);
	for (;;) {
		detail::Ring *growing = nullptr;	// its passed must have room first
		{
			const qos::SpinLock::Hold hold{detail::lock};
			std::uint32_t side = 0;
			auto *const connection = detail::connection_of(number, side);
			if (connection == nullptr || detail::held(program, detail::What::STREAM, number) == nullptr
				|| connection->is_closed[1 - side]) {
				return NO_SIZE;
			}
			if (data.empty()) {
				return 0;
			}
			auto &ring = connection->rings[1 - side];
			auto room = detail::room_in(ring);
			const auto index = number >> 1 & detail::INDEX_MASK;
			if (!std::ranges::all_of(passed, [&](const Passed &thing) { return detail::is_passable(program, thing, index); })) {
				return NOT_PASSED;
			}
			const auto passed_room = passed.size() * PASSED_ROOM;
			if (room == 0 || room < passed_room + 1) {
				return NOT_YET;
			}
			if (!detail::has_room(ring.passed, passed.size())) {
				growing = &ring;
			} else {
				for (const auto &thing : passed) {
					ring.passed.push_back({ring.taken + ring.used, thing});
					std::uint32_t passed_side = 0;
					if (thing.kind == PassedKind::STREAM) {
						++detail::connection_of(thing.number, passed_side)->holders[passed_side];
					} else if (thing.kind == PassedKind::LISTENER) {
						++detail::listener_of(thing.number)->holders;
					}
				}
				room -= static_cast<std::uint32_t>(passed_room);
				const auto count = static_cast<std::uint32_t>(std::min<std::size_t>(data.size(), room));
				const auto at = (ring.first + ring.used) % SOCKET_BUFFER;
				const auto until_end = std::min(count, SOCKET_BUFFER - at);
				memcpy(ring.bytes + at, data.data(), until_end);
				memcpy(ring.bytes, data.data() + until_end, count - until_end);
				ring.used += count;
				detail::wake(detail::What::STREAM, number ^ 1);	// the other side: something to receive
				return count;
			}
		}
		detail::make_room(growing->passed, passed.size());	// connections are never freed: growing stays valid
	}
}

std::uint32_t receive(const std::uint32_t program, const ::sockets::Stream stream, const std::span<std::byte> buffer,
	const std::span<Passed> passed, std::uint32_t &count)
{
	namespace detail = fs::local_sockets::detail;
	const auto number = static_cast<std::uint32_t>(stream);
	count = 0;
	for (;;) {
		std::size_t arriving = 0;	// holds needed for the streams and listeners that arrive
		{
			const qos::SpinLock::Hold hold{detail::lock};
			std::uint32_t side = 0;
			auto *const connection = detail::connection_of(number, side);
			if (connection == nullptr || detail::held(program, detail::What::STREAM, number) == nullptr) {
				return NO_SIZE;
			}
			auto &ring = connection->rings[side];
			if (ring.used == 0) {
				return connection->is_closed[1 - side] || buffer.empty() ? 0 : NOT_YET;
			}
			if (buffer.empty()) {
				return 0;
			}
			std::size_t riding = 0;	// on the next byte
			arriving = 0;
			while (riding < ring.passed.size() && ring.passed[riding].at == ring.taken) {
				const auto kind = ring.passed[riding].thing.kind;
				arriving += riding < passed.size() && kind != PassedKind::MEMORY ? 1 : 0;
				++riding;
			}
			if (detail::has_room(detail::holds, arriving)) {
				for (std::size_t i = 0; i < riding; ++i) {
					const auto entry = ring.passed.front();
					ring.passed.erase(ring.passed.begin());
					if (i >= passed.size()) {
						detail::let_go_in_flight(entry.thing);
						continue;
					}
					passed[i] = entry.thing;
					if (entry.thing.kind == PassedKind::STREAM) {
						detail::hold_arrived(program, detail::What::STREAM, entry.thing.number);
					} else if (entry.thing.kind == PassedKind::LISTENER) {
						detail::hold_arrived(program, detail::What::LISTENER, entry.thing.number);
					}
				}
				count = static_cast<std::uint32_t>(riding);
				const auto until_next = ring.passed.empty() ? ring.used : std::min(ring.used, ring.passed.front().at - ring.taken);
				const auto taken = static_cast<std::uint32_t>(std::min<std::size_t>(buffer.size(), until_next));
				const auto until_end = std::min(taken, SOCKET_BUFFER - ring.first);
				memcpy(buffer.data(), ring.bytes + ring.first, until_end);
				memcpy(buffer.data() + until_end, ring.bytes, taken - until_end);
				ring.first = (ring.first + taken) % SOCKET_BUFFER;
				ring.used -= taken;
				ring.taken += taken;
				detail::wake(detail::What::STREAM, number ^ 1);	// the other side: room to send
				return taken;
			}
		}
		detail::make_room(detail::holds, arriving);
	}
}

bool close(const std::uint32_t program, const ::sockets::Stream stream)
{
	namespace detail = fs::local_sockets::detail;
	const qos::SpinLock::Hold hold{detail::lock};
	auto *const entry = detail::held(program, detail::What::STREAM, static_cast<std::uint32_t>(stream));
	if (entry == nullptr) {
		return false;
	}
	detail::release(*entry, 1);
	detail::erase_released();
	return true;
}

bool close(const std::uint32_t program, const ::sockets::Listener listener)
{
	namespace detail = fs::local_sockets::detail;
	const qos::SpinLock::Hold hold{detail::lock};
	auto *const entry = detail::held(program, detail::What::LISTENER, static_cast<std::uint32_t>(listener));
	if (entry == nullptr) {
		return false;
	}
	detail::release(*entry, 1);
	detail::erase_released();
	return true;
}

std::uint32_t wait(const std::uint32_t program, const std::span<::sockets::WaitFor> things, const std::uint32_t timeout_ms)
{
	namespace detail = fs::local_sockets::detail;
	constexpr std::uint32_t LONGEST_MS = 4000000;	// in microseconds still a 32-bit number
	const auto thread = threads::self();
	const auto start = uptime::milliseconds();
	for (;;) {
		std::uint32_t count = 0;
		{
			const qos::SpinLock::Hold hold{detail::lock};
			count = detail::look(program, things);
		}
		const auto waited = uptime::milliseconds() - start;
		if (count != 0 || timeout_ms == 0 || (timeout_ms != ::sockets::NO_TIME_LIMIT && waited >= timeout_ms)) {
			return count;
		}
		detail::make_room(detail::waiting, things.size());
		if (!threads::prepare_wake()) {
			uptime::nap(1000);	// no flow to block (the program ends, or no room): the caller asks again
			const qos::SpinLock::Hold hold{detail::lock};
			return detail::look(program, things);
		}
		bool is_recorded = false;
		{
			const qos::SpinLock::Hold hold{detail::lock};
			if (detail::has_room(detail::waiting, things.size())) {
				for (const auto &thing : things) {
					const auto what = thing.kind == ::sockets::Kind::LISTENER ? detail::What::LISTENER : detail::What::STREAM;
					detail::waiting.push_back({program, thread, what, thing.handle});
				}
				is_recorded = true;
				count = detail::look(program, things);	// what came in between isn't missed
			}
		}
		if (is_recorded && count == 0) {
			const auto left = timeout_ms == ::sockets::NO_TIME_LIMIT ? 0 : timeout_ms - waited;
			static_cast<void>(threads::wait_for_wake(std::min(left, LONGEST_MS) * 1000));	// 0: no limit
		} else {
			threads::cancel_wake();
		}
		{
			const qos::SpinLock::Hold hold{detail::lock};
			std::erase_if(detail::waiting, [&](const detail::Waiting &entry) {
				return entry.program == program && entry.thread == thread;
			});
		}
		if (count != 0) {
			return count;
		}
	}
}

bool inherit(const std::uint32_t program, const std::uint32_t from)
{
	namespace detail = fs::local_sockets::detail;
	for (;;) {
		std::size_t wanted = 0;
		{
			const qos::SpinLock::Hold hold{detail::lock};
			wanted = static_cast<std::size_t>(std::ranges::count(detail::holds, from, &detail::Held::program));
		}
		if (wanted == 0) {
			return true;
		}
		detail::make_room(detail::holds, wanted);
		const qos::SpinLock::Hold hold{detail::lock};
		const auto size = detail::holds.size();
		if (static_cast<std::size_t>(std::ranges::count(detail::holds, from, &detail::Held::program)) != wanted
			|| !detail::has_room(detail::holds, wanted)) {
			continue;	// changed meanwhile
		}
		for (std::size_t i = 0; i < size; ++i) {
			const auto entry = detail::holds[i];	// a copy: push_back below moves nothing (there is room), but to be plain
			if (entry.program != from) {
				continue;
			}
			detail::holds.push_back({program, entry.what, entry.number, entry.count});
			std::uint32_t side = 0;
			if (entry.what == detail::What::STREAM) {
				if (auto *const connection = detail::connection_of(entry.number, side)) {
					connection->holders[side] += entry.count;
				}
			} else if (auto *const listener = detail::listener_of(entry.number)) {
				listener->holders += entry.count;
			}
		}
		return true;
	}
}

} // namespace fs::local_sockets
