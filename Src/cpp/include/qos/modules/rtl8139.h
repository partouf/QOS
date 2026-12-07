#pragma once

// The interface of the module rtl8139 (Src/modules/rtl8139/rtl8139_module.cpp):
// the driver of Realtek's RTL8139 Fast Ethernet cards (QEMU's rtl8139),
// every one it finds on PCI. Each card is a qos::net::NetworkDevice added
// to the module netdev as "rtl8139" and its number: that is how it is used
// (netstack, etc/network.conf). Plain C++: it needs nothing from QOS. Open
// to programs.

#include <cstdint>

namespace rtl8139 {

// rtl8139::count() -> how many cards the driver runs
std::uint32_t count();

} // namespace rtl8139
