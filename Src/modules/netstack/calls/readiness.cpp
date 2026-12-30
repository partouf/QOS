// Waiting for several at once (see readiness.h)
#include "calls/readiness.h"

#include "stack.h"
#include "calls/waiters.h"

#include "qos/modules/uptime.h"

#include <cstdint>
#include <span>
#include <vector>

namespace netstack::readiness::detail {

constexpr std::uint32_t ALL = sockets::READABLE | sockets::WRITABLE;

waiters::Object object_of(const sockets::WaitFor &thing)
{
	switch (thing.kind) {
	case sockets::Kind::DATAGRAM: return waiters::of(static_cast<Binding>(thing.handle));
	case sockets::Kind::STREAM: return waiters::of(static_cast<Connection>(thing.handle));
	default: break;
	}
	return waiters::of(static_cast<Listener>(thing.handle));
}

std::vector<waiters::Object> objects_of(const std::span<const sockets::WaitFor> things)
{
	std::vector<waiters::Object> objects;
	objects.reserve(things.size());
	for (const auto &thing : things) {
		objects.push_back(object_of(thing));
	}
	return objects;
}

// What thing has of what it asks for now (an unknown kind: all of it)
std::uint32_t ready_events(const sockets::WaitFor &thing)
{
	std::uint32_t ready = ALL;
	switch (thing.kind) {
	case sockets::Kind::DATAGRAM:
		ready = (stack::ports().can_take(static_cast<Binding>(thing.handle)) ? sockets::READABLE : 0) | sockets::WRITABLE;
		break;
	case sockets::Kind::STREAM:
		if (const auto status = stack::tcp().status(static_cast<Connection>(thing.handle))) {
			const bool has_ended = status->state == tcp::State::CLOSED;
			ready = (status->readable > 0 || status->has_peer_closed || has_ended ? sockets::READABLE : 0)
				| (status->writable > 0 || has_ended ? sockets::WRITABLE : 0);
		}
		break;
	case sockets::Kind::LISTENER:
		ready = stack::tcp().can_accept(static_cast<Listener>(thing.handle)) ? sockets::READABLE : 0;
		break;
	default:
		break;	// other modules'
	}
	return ready & thing.events;
}

// Every thing's ready; how many have any
std::uint32_t look(const std::span<sockets::WaitFor> things)
{
	std::uint32_t count = 0;
	for (auto &thing : things) {
		thing.ready = ready_events(thing);
		count += thing.ready != 0 ? 1 : 0;
	}
	return count;
}

} // namespace netstack::readiness::detail

namespace netstack::readiness {

std::uint32_t watch(const std::span<sockets::WaitFor> things)
{
	namespace detail = netstack::readiness::detail;
	return waiters::record(detail::objects_of(things)) ? detail::look(things) : sockets::NOT_WATCHED;
}

std::uint32_t wait(const std::span<sockets::WaitFor> things, const std::uint32_t timeout_ms)
{
	namespace detail = netstack::readiness::detail;
	const auto objects = detail::objects_of(things);
	const auto start = uptime::milliseconds();
	for (;;) {
		stack::step();	// what the cards hold first, also with a timeout of 0
		if (const auto count = detail::look(things); count != 0) {
			return count;
		}
		if (!waiters::wait(objects, start, timeout_ms, [&] { return detail::look(things) != 0; })) {
			return 0;
		}
	}
}

} // namespace netstack::readiness
