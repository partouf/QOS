// Sending (see transmit.h)
#include "transmit.h"
#include "link/link.h"

#include <array>
#include <cstddef>
#include <cstring>
#include <span>

namespace netstack::transmit {

bool write_ipv4(const std::span<std::byte> frame, Interface &interface, const ipv4::Address source,
	const ipv4::Address destination, const ipv4::Protocol protocol)
{
	return frame.size() >= PROTOCOL_START && ipv4::write_header(frame.subspan(IPV4_START), {.source = source,
		.destination = destination, .protocol = protocol, .identification = interface.next_identification()});
}

SendResult udp_datagram(const routing::Route &route, const udp::Port local_port, const udp::Endpoint &remote,
	const std::span<const std::byte> payload)
{
	constexpr std::uint32_t PAYLOAD_START = PROTOCOL_START + udp::HEADER_SIZE;
	if (payload.size() > MAX_UDP_PAYLOAD) {
		return SendResult::TOO_BIG;
	}
	auto &interface = *route.interface;
	std::array<std::byte, qos::net::MAX_FRAME> buffer;
	const auto frame = std::span{buffer}.first(PAYLOAD_START + payload.size());
	memcpy(frame.data() + PAYLOAD_START, payload.data(), payload.size());
	const udp::Endpoint local{route.source, local_port};
	if (!udp::write_header(frame.subspan(PROTOCOL_START), local, remote)
		|| !write_ipv4(frame, interface, local.address, remote.address, ipv4::Protocol::UDP)) {
		return SendResult::TOO_BIG;
	}
	return link::send_ipv4(interface, frame, route.next_hop);
}

} // namespace netstack::transmit
