// Addresses and endpoints between the interface and the stack (conversions.h)
#include "calls/conversions.h"

namespace netstack::conversions {

ipv4::Address to_ipv4(const Address &address)
{
	return ipv4::Address{address.octets[0], address.octets[1], address.octets[2], address.octets[3]};
}

Address from_ipv4(const ipv4::Address address)
{
	return Address{{address.octet(0), address.octet(1), address.octet(2), address.octet(3)}};
}

udp::Endpoint to_udp(const Endpoint &endpoint)
{
	return udp::Endpoint{to_ipv4(endpoint.address), udp::Port{endpoint.port}};
}

Endpoint from_udp(const udp::Endpoint &endpoint)
{
	return Endpoint{from_ipv4(endpoint.address), endpoint.port.value};
}

tcp::Endpoint to_tcp(const Endpoint &endpoint)
{
	return tcp::Endpoint{to_ipv4(endpoint.address), tcp::Port{endpoint.port}};
}

} // namespace netstack::conversions
