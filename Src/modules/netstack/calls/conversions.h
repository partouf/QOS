#pragma once
// Addresses and endpoints between netstack's interface (plain octets and
// ports) and the stack's types (conversions.cpp)
#include "ip/ipv4.h"
#include "tcp/tcp_segment.h"
#include "ip/udp.h"

#include "qos/modules/netstack.h"

namespace netstack::conversions {

ipv4::Address to_ipv4(const Address &address);
Address from_ipv4(ipv4::Address address);
udp::Endpoint to_udp(const Endpoint &endpoint);
Endpoint from_udp(const udp::Endpoint &endpoint);
tcp::Endpoint to_tcp(const Endpoint &endpoint);

} // namespace netstack::conversions
