// ifconfig: the network devices (the module netdev) with their settings
// (the module netstack, from etc/network.conf), one line each: driver and
// number, MAC address, link, then every address/prefix and the gateway, or
// that it has none. Read-only: the settings come from etc/network.conf. Exits with 0.
//
//   e1000 0  52:54:00:12:34:56  link up    10.0.2.15/24  gateway 10.0.2.2
#include "qos/modules/netdev.h"
#include "qos/modules/netstack.h"
#include "qos/runtime/print.h"

#include <cstdint>

int main()
{
	netdev::Device device;
	std::uint32_t index = 0;
	for (; netdev::device(index, device); ++index) {
		const auto &mac = device.mac;
		qos::runtime::print("{} {}  {:02X}:{:02X}:{:02X}:{:02X}:{:02X}:{:02X}  {:<9}", device.driver_view(), device.number,
			mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], device.is_link_up ? "link up" : "no link");
		netstack::InterfaceInfo info;
		if (!netstack::interface(device.driver_view(), device.number, info)) {
			qos::runtime::println("  (not configured)");
			continue;
		}
		netstack::AddressInfo address;
		for (std::uint32_t i = 0; netstack::address(device.driver_view(), device.number, i, address); ++i) {
			const auto &octets = address.address.octets;
			qos::runtime::print("  {}.{}.{}.{}/{}", octets[0], octets[1], octets[2], octets[3], address.prefix_length);
		}
		if (info.has_gateway) {
			const auto &gateway = info.gateway.octets;
			qos::runtime::print("  gateway {}.{}.{}.{}", gateway[0], gateway[1], gateway[2], gateway[3]);
		}
		qos::runtime::print("\n");
	}
	if (index == 0) {
		qos::runtime::println("ifconfig: no network devices");
	}
	return 0;
}
