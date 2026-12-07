#pragma once

// The receive path above the link: an IPv4 packet that arrived on an
// interface, checked and read (ipv4, udp) and, if it is a UDP datagram for
// this host, handed to the binding of its port (ports.h). Anything else
// (other protocols, packets for other hosts, broken ones) is dropped: no
// ICMP answers yet.

#include "interface.h"
#include "ports.h"

#include <cstddef>
#include <span>

namespace netstack::deliver {

void ipv4_packet(Ports &ports, Interface &interface, std::span<const std::byte> packet);

} // namespace netstack::deliver
