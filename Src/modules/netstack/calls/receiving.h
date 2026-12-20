#pragma once

// Waiting for a datagram on a binding: the waiter does the stack's work
// first (polling::step: every interface; a binding to any address takes
// datagrams from each), which delivers every frame that arrived to whoever
// it is for; then, until its own queue has one or the time is up, it waits
// to be woken (waiters.h).

#include "calls/ports.h"
#include "qos/modules/netstack.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>

namespace netstack::receiving {

// step: the stack's work (polling::step with the module's tables); the
// datagram's payload is copied into out (as much as fits)
[[nodiscard]] std::expected<TakenDatagram, ReceiveResult> wait_for_datagram(Ports &ports, void (*step)(),
	Binding binding, std::span<std::byte> out, std::uint32_t timeout_ms);

} // namespace netstack::receiving
