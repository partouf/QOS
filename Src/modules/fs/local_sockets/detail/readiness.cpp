// What waiting programs ask for and what is ready (see readiness.h)
#include "local_sockets/detail/readiness.h"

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
	if (thing.kind == ::sockets::Kind::EVENTS) {
		return (events::has_event(events::caller_mailbox()) ? ::sockets::READABLE : 0) & thing.events;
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

} // namespace fs::local_sockets::detail
