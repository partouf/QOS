#pragma once

// Who waits for what: a flow (a program's number and a thread id,
// threads::self) that waits in a netstack call until a binding, a
// connection or a listener changes records itself on it, and whoever
// changes it (receiving, TCP's timers, closing) wakes it (threads::wake).
// The waiting flow doesn't use its core meanwhile; something else steps
// the stack: the boot processor's background work, at once after a card's
// interrupt and at every tick, or another program's call. While a card
// has no interrupt, a wait ends after a rest as well: the flow reads it. Without a flow to block (the kernel's own work,
// the program ending), a wait rests instead (polling::rest). The table's
// own lock is a leaf: taken under any of netstack's locks, none under it.

#include "polling.h"

#include "qos/modules/netstack.h"
#include "qos/modules/threads.h"
#include "qos/modules/uptime.h"

#include <cstdint>
#include <span>

namespace netstack::waiters {

enum class Kind : std::uint8_t {
	BINDING,	// a UDP binding: a datagram arrived
	CONNECTION,	// a TCP connection: data, room to send, a state (connected, closed, ...)
	LISTENER,	// a TCP listener: a connection to accept
};

struct Object {
	Kind kind;
	std::uint32_t number;	// the Binding's, Connection's or Listener's

	friend bool operator==(const Object &, const Object &) = default;
};

constexpr Object of(const Binding binding)
{
	return {Kind::BINDING, static_cast<std::uint32_t>(binding)};
}

constexpr Object of(const Connection connection)
{
	return {Kind::CONNECTION, static_cast<std::uint32_t>(connection)};
}

constexpr Object of(const Listener listener)
{
	return {Kind::LISTENER, static_cast<std::uint32_t>(listener)};
}

// Wake every flow recorded on object (from any core, any lock held)
void changed(Object object);

// Record the calling flow on objects (after threads::prepare_wake); false
// if there is no memory for it
[[nodiscard]] bool record(std::span<const Object> objects);

// Take back what the calling flow recorded
void forget();

// Whether a card has no interrupt (NetworkDevice::is_polled): then a wait
// ends after a rest, and the waiting flow reads the cards itself
[[nodiscard]] bool must_poll();

// One wait of a loop that waits since start (uptime::milliseconds) at
// most timeout_ms, after its look found nothing: until one of objects
// changes, or the time is up; false if it was up already. is_ready() looks
// once more after recording (it mustn't step the stack): what came in
// between isn't missed.
template <typename IsReady>
bool wait(const std::span<const Object> objects, const std::uint32_t start, const std::uint32_t timeout_ms,
	const IsReady &is_ready)
{
	constexpr std::uint32_t LONGEST_MS = 4000000;	// in microseconds still a 32-bit number
	const auto waited = uptime::milliseconds() - start;
	if (waited >= timeout_ms) {
		return false;
	}
	if (!threads::prepare_wake()) {
		polling::rest(start);
		return true;
	}
	if (!record(objects)) {
		threads::cancel_wake();
		polling::rest(start);
		return true;
	}
	if (is_ready()) {
		forget();
		threads::cancel_wake();
		return true;
	}
	const auto left = timeout_ms - waited;
	auto microseconds = (left < LONGEST_MS ? left : LONGEST_MS) * 1000;
	if (must_poll()) {
		const auto rest = polling::rest_length(start);
		microseconds = rest < microseconds ? rest : microseconds;
	}
	static_cast<void>(threads::wait_for_wake(microseconds));
	forget();
	return true;
}

} // namespace netstack::waiters
