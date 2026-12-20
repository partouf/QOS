#pragma once

// Sending: a frame is assembled as the layers nest (payload in place
// first, then the protocol's header, the IPv4 header and, by the link, the
// Ethernet header in front of it). The IPv4 part is shared: UDP datagrams
// go out here along a route (routing.h), waiting for ARP if they must; TCP
// builds its segments in tcp_table and hands them to the link itself
// (never waiting).

#include "link/ethernet.h"
#include "link/interface.h"
#include "ip/ipv4.h"
#include "ip/routing.h"
#include "ip/udp.h"
#include "qos/modules/netstack.h"

#include <cstddef>
#include <cstdint>
#include <span>

namespace netstack::transmit {

// Where each layer starts in a frame
constexpr std::uint32_t IPV4_START = ethernet::HEADER_SIZE;
constexpr std::uint32_t PROTOCOL_START = IPV4_START + ipv4::HEADER_SIZE;	// UDP's or TCP's header

// Write the IPv4 header into frame (room for the Ethernet header, then the
// packet: the protocol's bytes already in place from PROTOCOL_START on,
// whole), with the interface's next identification; false if it doesn't fit
[[nodiscard]] bool write_ipv4(std::span<std::byte> frame, Interface &interface, ipv4::Address source,
	ipv4::Address destination, ipv4::Protocol protocol);

[[nodiscard]] SendResult udp_datagram(const routing::Route &route, udp::Port local_port, const udp::Endpoint &remote,
	std::span<const std::byte> payload);

} // namespace netstack::transmit
