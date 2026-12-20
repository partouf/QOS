#pragma once

// Which interface a packet leaves from, from which of its addresses, and
// to which next hop. Bound to an address: that address's interface, its
// network directly, else its gateway. Not bound (any address): the first
// interface the destination is on the network of, else the first with a
// gateway; the source is then the address on the next hop's network.

#include "link/interface.h"
#include "ip/ipv4.h"
#include "qos/modules/netstack.h"

#include <expected>
#include <optional>

namespace netstack::routing {

struct Route {
	Interface *interface;
	ipv4::Address source;
	ipv4::Address next_hop;
};

// NO_INTERFACE if the bound address is on no interface (or there is none),
// NO_ROUTE if nothing reaches the destination
[[nodiscard]] std::expected<Route, SendResult> route(Interfaces &interfaces, ipv4::Address destination,
	std::optional<ipv4::Address> bound_source);

} // namespace netstack::routing
