#pragma once

// The interface of the module e1000 (Src/modules/e1000/e1000_module.cpp):
// the driver of Intel's 8254x/82574 Gigabit Ethernet cards (QEMU's e1000
// and e1000e), every one it finds on PCI. Each card is a
// qos::net::NetworkDevice added to the module netdev as "e1000" and its
// number: that is how it is used (netstack, etc/network.conf). Plain C++:
// it needs nothing from QOS. Modules only.

#include <cstdint>

namespace e1000 {

// e1000::count() -> how many cards the driver runs
std::uint32_t count();

} // namespace e1000
