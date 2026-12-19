// Waiting for several at once (see readiness.h)
#include "readiness.h"

#include "stack.h"
#include "waiters.h"

#include "qos/modules/uptime.h"

#include <cstdint>
#include <span>
#include <vector>

namespace netstack::readiness::detail {

constexpr std::uint32_t ALL = WAIT_READABLE | WAIT_WRITABLE;

waiters::Object object_of(const WaitFor &thing)
{
	switch (thing.kind) {
	case WaitKind::BINDING: return waiters::of(static_cast<Binding>(thing.number));
	case WaitKind::CONNECTION: return waiters::of(static_cast<Connection>(thing.number));
	case WaitKind::LISTENER: break;
	}
	return waiters::of(static_cast<Listener>(thing.number));
}

// What thing has of what it asks for now (an unknown kind: all of it)
std::uint32_t ready_events(const WaitFor &thing)
{
	std::uint32_t ready = ALL;
	switch (thing.kind) {
	case WaitKind::BINDING:
		ready = (stack::ports().can_take(static_cast<Binding>(thing.number)) ? WAIT_READABLE : 0) | WAIT_WRITABLE;
		break;
	case WaitKind::CONNECTION:
		if (const auto status = stack::tcp().status(static_cast<Connection>(thing.number))) {
			const bool has_ended = status->state == tcp::State::CLOSED;
			ready = (status->readable > 0 || status->has_peer_closed || has_ended ? WAIT_READABLE : 0)
				| (status->writable > 0 || has_ended ? WAIT_WRITABLE : 0);
		}
		break;
	case WaitKind::LISTENER:
		ready = stack::tcp().can_accept(static_cast<Listener>(thing.number)) ? WAIT_READABLE : 0;
		break;
	}
	return ready & thing.events;
}

// Every thing's ready; how many have any
std::uint32_t look(const std::span<WaitFor> things)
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

std::uint32_t wait(const std::span<WaitFor> things, const std::uint32_t timeout_ms)
{
	namespace detail = netstack::readiness::detail;
	std::vector<waiters::Object> objects;
	objects.reserve(things.size());
	for (const auto &thing : things) {
		objects.push_back(detail::object_of(thing));
	}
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
