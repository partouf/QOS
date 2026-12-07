#pragma once

// Sending a UDP datagram through an interface: the frame is assembled as
// the layers nest (payload in place first, then the UDP header, the IPv4
// header and, by the link, the Ethernet header in front of it) and handed
// to the link layer.

#include "interface.h"
#include "udp.h"
#include "qos/modules/netstack.h"

#include <cstddef>
#include <span>

namespace netstack::transmit {

[[nodiscard]] SendResult udp_datagram(Interface &interface, udp::Port local_port, const udp::Endpoint &remote,
	std::span<const std::byte> payload);

} // namespace netstack::transmit
