#pragma once
// Addresses and endpoints between netsockets' interface and netstack's
// (conversions.cpp): the same values, in each module's own types

#include "qos/modules/netsockets.h"
#include "qos/modules/netstack.h"

namespace netsockets::conversions {

netstack::Address to_netstack(const Address &address);
netstack::Endpoint to_netstack(const Endpoint &endpoint);
Address from_netstack(const netstack::Address &address);
Endpoint from_netstack(const netstack::Endpoint &endpoint);

} // namespace netsockets::conversions
