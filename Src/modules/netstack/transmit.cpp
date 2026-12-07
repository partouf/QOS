// Sending UDP datagrams (see transmit.h)
#include "transmit.h"
#include "ethernet.h"
#include "ipv4.h"
#include "link.h"

#include <array>
#include <cstddef>
#include <cstring>
#include <span>

namespace netstack::transmit::detail {

// Where each layer starts in a frame
constexpr std::uint32_t IPV4_START = ethernet::HEADER_SIZE;
constexpr std::uint32_t UDP_START = IPV4_START + ipv4::HEADER_SIZE;
constexpr std::uint32_t PAYLOAD_START = UDP_START + udp::HEADER_SIZE;

} // namespace netstack::transmit::detail

namespace netstack::transmit {

SendResult udp_datagram(Interface &interface, const udp::Port local_port, const udp::Endpoint &remote,
	const std::span<const std::byte> payload)
{
	namespace detail = netstack::transmit::detail;
	if (payload.size() > MAX_UDP_PAYLOAD) {
		return SendResult::TOO_BIG;
	}
	const auto next_hop = interface.next_hop(remote.address);
	if (!next_hop) {
		return SendResult::NO_ROUTE;
	}
	std::array<std::byte, qos::net::MAX_FRAME> buffer;
	const auto frame = std::span{buffer}.first(detail::PAYLOAD_START + payload.size());
	memcpy(frame.data() + detail::PAYLOAD_START, payload.data(), payload.size());
	const udp::Endpoint local{interface.address(), local_port};
	if (!udp::write_header(frame.subspan(detail::UDP_START), local, remote)
		|| !ipv4::write_header(frame.subspan(detail::IPV4_START), {.source = local.address, .destination = remote.address,
			.protocol = ipv4::Protocol::UDP, .identification = interface.next_identification()})) {
		return SendResult::TOO_BIG;
	}
	return link::send_ipv4(interface, frame, *next_hop);
}

} // namespace netstack::transmit
