// Addresses and endpoints between netsockets and netstack (conversions.h)
#include "conversions.h"

#include "qos/modules/netsockets.h"
#include "qos/modules/netstack.h"

namespace netsockets::conversions {

netstack::Address to_netstack(const Address &address)
{
	return netstack::Address{{address.octets[0], address.octets[1], address.octets[2], address.octets[3]}};
}

netstack::Endpoint to_netstack(const Endpoint &endpoint)
{
	return netstack::Endpoint{.address = to_netstack(endpoint.address), .port = endpoint.port};
}

Address from_netstack(const netstack::Address &address)
{
	return Address{{address.octets[0], address.octets[1], address.octets[2], address.octets[3]}};
}

Endpoint from_netstack(const netstack::Endpoint &endpoint)
{
	return Endpoint{.address = from_netstack(endpoint.address), .port = endpoint.port};
}

} // namespace netsockets::conversions
