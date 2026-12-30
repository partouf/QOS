#pragma once
#include "ip/ipv4.h"

#include "qos/modules/netstack.h"

#include <cstdint>

namespace netstack::pings {

// One echo request to destination, and the wait for its answer
PingResult ping(ipv4::Address destination, std::uint32_t timeout_ms);

} // namespace netstack::pings
