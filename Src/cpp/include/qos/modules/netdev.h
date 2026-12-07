#pragma once

// The interface of the module netdev (Src/modules/netdev/netdev_module.cpp):
// the network devices, by driver and number. A driver (e1000, ...) adds
// each device it runs, a qos::net::NetworkDevice (qos/net/network_device.h),
// under its module's name and the device's number; whoever sends and
// receives frames (netstack) finds it there, without knowing the driver.
// Plain C++: it needs nothing from QOS. Modules only: a device is a C++
// object in the kernel area, passed as its address (exports take numbers).
//
//   netdev::add("e1000", 0, reinterpret_cast<std::uintptr_t>(static_cast<qos::net::NetworkDevice *>(card)));
//   auto *device = reinterpret_cast<qos::net::NetworkDevice *>(netdev::find("e1000", 0));

#include <cstdint>
#include <string_view>

namespace netdev {

constexpr std::uint32_t MAX_DRIVER_NAME = 15;	// a module name's limit

// netdev::add(driver, number, device) -> whether the device is now known as
// that driver's number number (false if that pair is taken, the table is
// full or the name too long)
bool add(std::string_view driver, std::uint32_t number, std::uintptr_t device);

// netdev::find(driver, number) -> the device (a qos::net::NetworkDevice *
// as a number), 0 if there is none
std::uintptr_t find(std::string_view driver, std::uint32_t number);

} // namespace netdev
