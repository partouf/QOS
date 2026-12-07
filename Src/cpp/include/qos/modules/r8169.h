#pragma once

// The interface of the module r8169 (Src/modules/r8169/r8169_module.cpp):
// the driver of Realtek's RTL8168/8111 (PCIe) and RTL8169 (PCI) Gigabit
// Ethernet cards, every one it finds on PCI. Each card is a
// qos::net::NetworkDevice added to the module netdev as "r8169" and its
// number: that is how it is used (netstack, etc/network.conf). Plain C++:
// it needs nothing from QOS. Open to programs.

#include <cstdint>

namespace r8169 {

// r8169::count() -> how many cards the driver runs
std::uint32_t count();

} // namespace r8169
