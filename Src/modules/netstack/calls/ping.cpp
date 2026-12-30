#include "calls/ping.h"

#include "ip/icmp.h"
#include "ip/routing.h"
#include "link/link.h"
#include "polling.h"
#include "stack.h"
#include "transmit.h"

#include "qos/modules/uptime.h"

#include <array>
#include <cstddef>
#include <optional>
#include <span>

namespace netstack::pings::detail {

constexpr std::uint32_t DATA_SIZE = 32;

PingResult result_of(const SendResult refused)
{
	switch (refused) {
	case SendResult::NO_INTERFACE:
		return PingResult::NO_INTERFACE;
	case SendResult::NO_ROUTE:
		return PingResult::NO_ROUTE;
	case SendResult::NO_NEIGHBOUR:
		return PingResult::NO_NEIGHBOUR;
	default:
		return PingResult::NOT_SENT;
	}
}

} // namespace netstack::pings::detail

namespace netstack::pings {

PingResult ping(const ipv4::Address destination, const std::uint32_t timeout_ms)
{
	const auto route = routing::route(stack::interfaces(), destination, std::nullopt);
	if (!route) {
		return detail::result_of(route.error());
	}
	std::array<std::byte, transmit::PROTOCOL_START + icmp::HEADER_SIZE + detail::DATA_SIZE> frame{};
	const auto sequence = stack::echo_requests().add(destination);
	if (!icmp::write_echo_request(std::span{frame}.subspan(transmit::PROTOCOL_START), sequence)
		|| !transmit::write_ipv4(frame, *route->interface, route->source, destination, ipv4::Protocol::ICMP)) {
		return PingResult::NOT_SENT;
	}
	const auto sent = link::send_ipv4(*route->interface, frame, route->next_hop);
	if (sent != SendResult::SENT) {
		return detail::result_of(sent);
	}
	const auto start = uptime::milliseconds();
	for (;;) {
		stack::step();
		if (stack::echo_requests().is_answered(sequence)) {
			return PingResult::ANSWERED;
		}
		if (uptime::milliseconds() - start >= timeout_ms) {
			return PingResult::NO_ANSWER;
		}
		polling::rest(start);
	}
}

} // namespace netstack::pings
