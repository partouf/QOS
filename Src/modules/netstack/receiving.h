#pragma once

// Waiting for a datagram on a binding: with no interrupts yet, the waiter
// reads the interfaces itself (link::poll; all of them: a binding to any
// address takes datagrams from each), which delivers every frame that
// arrived to whoever it is for, until its own queue has one or the time is
// up.

#include "interface.h"
#include "ports.h"
#include "qos/modules/netstack.h"

#include <cstdint>
#include <expected>

namespace netstack::receiving {

[[nodiscard]] std::expected<ReceivedDatagram, ReceiveResult> wait_for_datagram(Ports &ports, Interfaces &interfaces,
	Binding binding, std::uint32_t timeout_ms);

} // namespace netstack::receiving
