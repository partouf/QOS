// The local sockets' table (see socket_table.h)
#include "local_sockets/detail/socket_table.h"
#include "local_sockets/detail/passing.h"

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

constinit qos::SpinLock lock;
std::vector<Connection *> connections;
std::vector<ListenerEntry *> listeners;
std::vector<Held> holds;
std::vector<Waiting> waiting;
std::uint64_t arrivals = 0;
std::uint32_t ended_mailbox = events::NONE;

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

void erase_released()
{
	std::erase_if(holds, [](const Held &entry) { return entry.count == 0; });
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
