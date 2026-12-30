// UDP for netstack's callers (bindings.h)
#include "calls/bindings.h"

#include "calls/conversions.h"
#include "calls/receiving.h"
#include "ip/routing.h"
#include "stack.h"
#include "transmit.h"

#include "qos/modules/netstack.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>

namespace netstack::bindings {

Binding bind(const BindSetup &setup)
{
	const auto local = conversions::to_ipv4(setup.local.address);
	const auto local_address = local == ipv4::ANY ? std::nullopt : std::optional{local};
	if (local_address && stack::interfaces().owner_of(*local_address) == nullptr) {
		return Binding::NONE;	// not an address of this host
	}
	const auto remote = setup.has_remote ? std::optional{conversions::to_udp(setup.remote)} : std::nullopt;
	return stack::ports().bind(local_address, udp::Port{setup.local.port}, remote).value_or(Binding::NONE);
}

std::uint16_t local_port(const Binding binding)
{
	const auto bound = stack::ports().find(binding);
	return bound ? bound->port.value : 0;
}

bool unbind(const Binding binding)
{
	return stack::ports().unbind(binding);
}

SendResult send(const Binding binding, const Destination &destination, const std::span<const std::byte> payload)
{
	const auto bound = stack::ports().find(binding);
	if (!bound) {
		return SendResult::BAD_ARGUMENTS;
	}
	const auto remote = conversions::to_udp(destination.to);
	auto source = bound->address;
	const auto from = conversions::to_ipv4(destination.from);
	if (from != ipv4::ANY && !stack::is_broadcast(from)) {	// a broadcast: what a broadcast was sent to; choose
		if ((bound->address && *bound->address != from) || stack::interfaces().owner_of(from) == nullptr) {
			return SendResult::BAD_ARGUMENTS;	// not the binding's, or not this host's
		}
		source = from;
	}
	const auto route = routing::route(stack::interfaces(), remote.address, source);
	if (!route) {
		return route.error();
	}
	const auto result = transmit::udp_datagram(*route, bound->port, remote, payload);
	stack::step_if_wanted();	// to this host: it arrives now
	return result;
}

std::expected<ReceivedInfo, ReceiveResult> receive(const Binding binding, const std::span<std::byte> buffer,
	const std::uint32_t timeout_ms)
{
	const auto datagram = receiving::wait_for_datagram(stack::ports(), stack::step, binding, buffer, timeout_ms);
	if (!datagram) {
		return std::unexpected{datagram.error()};
	}
	return ReceivedInfo{.size = datagram->size, .source = conversions::from_udp(datagram->source),
		.local = conversions::from_ipv4(datagram->local), .truncated = datagram->is_truncated, .reserved = 0};
}

} // namespace netstack::bindings
