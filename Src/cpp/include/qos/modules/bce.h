#pragma once

// The interface of the module bce (Src/modules/bce/bce_module.cpp): the
// driver of Broadcom's NetXtreme II BCM5709 and BCM5716 Gigabit Ethernet
// chips (Docs/Bce.md), every copper port it finds on PCI. Each port is a
// qos::net::NetworkDevice added to the module netdev as "bce" and its
// number: that is how it is used (netstack, etc/network.conf). Plain C++:
// it needs nothing from QOS. Modules only.

#include <cstdint>

namespace bce {

// bce::count() -> how many ports the driver runs
std::uint32_t count();

} // namespace bce
