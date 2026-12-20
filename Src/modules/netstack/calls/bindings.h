#pragma once
// UDP for netstack's callers (bindings.cpp): a binding (a local address or
// any, a port, maybe a remote endpoint) in the stack's table (ports.h),
// datagrams sent along a route and received by waiting (stepping).
#include "qos/modules/netstack.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>

namespace netstack::bindings {

// Binding::NONE if refused (the local address isn't this host's, the port is taken)
Binding bind(const BindSetup &setup);
std::uint16_t local_port(Binding binding);	// 0: no such binding
bool unbind(Binding binding);
SendResult send(Binding binding, const Destination &destination, std::span<const std::byte> payload);
std::expected<ReceivedInfo, ReceiveResult> receive(Binding binding, std::span<std::byte> buffer, std::uint32_t timeout_ms);

} // namespace netstack::bindings
