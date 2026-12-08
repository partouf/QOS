#pragma once

// The interface of the module netdev (Src/modules/netdev/netdev_module.cpp):
// the network devices, by driver and number. A driver (e1000, ...) adds
// each device it runs, a qos::net::NetworkDevice (qos/net/network_device.h),
// under its module's name and the device's number; whoever sends and
// receives frames (netstack) finds it there, without knowing the driver.
// Plain C++: it needs nothing from QOS. Adding and finding are for modules
// only: a device is a C++ object in the kernel area, passed as its address
// (exports take numbers). Listing is open to programs (bin/ifconfig).
//
//   netdev::add("e1000", 0, reinterpret_cast<std::uintptr_t>(static_cast<qos::net::NetworkDevice *>(card)));
//   auto *device = reinterpret_cast<qos::net::NetworkDevice *>(netdev::find("e1000", 0));

#include <cstdint>
#include <span>
#include <string_view>

namespace netdev {

constexpr std::uint32_t MAX_DRIVER_NAME = 15;	// a module name's limit

// netdev::add(driver, number, device) -> whether the device is now known as
// that driver's number number (false if that pair is taken, the table is
// full or the name too long)
[[nodiscard]] bool add(std::string_view driver, std::uint32_t number, std::uintptr_t device);

// netdev::find(driver, number) -> the device (a qos::net::NetworkDevice *
// as a number), 0 if there is none
std::uintptr_t find(std::string_view driver, std::uint32_t number);

// What a device says about itself, for listing
struct Device {
	char driver[16];
	std::uint32_t driver_length;
	std::uint32_t number;
	std::uint8_t mac[6];
	bool is_link_up;
	std::uint8_t reserved;

	constexpr std::string_view driver_view() const
	{
		return {driver, driver_length < sizeof(driver) ? driver_length : sizeof(driver)};
	}
};
static_assert(sizeof(Device) == 32);

// netdev::device(index, out) -> fills a Device (out exactly sizeof(Device)
// bytes) for the index-th device added; false past the last. Call the
// overload below.
[[nodiscard]] bool device(std::uint32_t index, std::span<char> out);

[[nodiscard]] inline bool device(const std::uint32_t index, Device &device)
{
	return netdev::device(index, std::span<char>{reinterpret_cast<char *>(&device), sizeof(device)});
}

} // namespace netdev
