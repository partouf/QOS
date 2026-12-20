// The local sockets' table (socket_table.cpp): streams, listeners, the
// holds programs have on them and who waits, all under one lock
#pragma once

#include "local_sockets/local_sockets.h"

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

extern qos::SpinLock lock;	// everything below
extern std::vector<Connection *> connections;
extern std::vector<ListenerEntry *> listeners;
extern std::vector<Held> holds;
extern std::vector<Waiting> waiting;
extern std::uint64_t arrivals;
extern std::uint32_t ended_mailbox;	// programs::TOPIC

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

// All below: the lock is held (forget and on_background take it)

std::uint32_t stream_number(const std::uint32_t index, const std::uint32_t generation, const std::uint32_t side);
std::uint32_t listener_number(const std::uint32_t index, const std::uint32_t generation);
std::uint32_t next_generation(const std::uint32_t generation);
Connection *connection_of(const std::uint32_t number, std::uint32_t &side);
ListenerEntry *listener_of(const std::uint32_t number);
Held *held(const std::uint32_t program, const What what, const std::uint32_t number);
std::uint32_t room_in(const Ring &ring);
void wake(const What what, const std::uint32_t number);
void close_side(Connection &connection, const std::uint32_t index, const std::uint32_t side);
void close_listener(ListenerEntry &listener, const std::uint32_t index);
void let_go(const What what, const std::uint32_t number, const std::uint32_t count);
void release(Held &entry, const std::uint32_t count);
void erase_released();
void forget(const std::uint32_t program);
void on_background(std::uintptr_t);

} // namespace fs::local_sockets::detail
