// The ring 0 module netstack: IPv4 and UDP over the network devices of the
// module netdev (interface: qos/modules/netstack.h). This file is only the
// exports: it turns their plain types into the stack's and calls the
// layers, each in files of its own:
//
//   protocols (bytes in, bytes out; tested on the host): byte_order.h,
//     checksum, ipv4, udp, ethernet, arp, neighbours
//   interface: a device with its settings and neighbours; the table of them
//   link: Ethernet frames and ARP on an interface's device
//   transmit: a UDP datagram assembled and handed to the link
#include "interface.h"
#include "transmit.h"
#include "qos/modules/netstack.h"
#include "qos/abi/module_api.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>

namespace netstack::detail {

// Made by init() (no global constructors in a module)
Interfaces *interfaces;

ipv4::Address address_of(const Address &address)
{
	return ipv4::Address{address.octets[0], address.octets[1], address.octets[2], address.octets[3]};
}

template <typename T>
bool copy_from(const std::span<const char> bytes, T &out)
{
	if (bytes.size() != sizeof(T)) {
		return false;
	}
	memcpy(&out, bytes.data(), sizeof(T));
	return true;
}

std::uint32_t init(const qos::module_api::Environment &)
{
	interfaces = new Interfaces;
	return 0;
}

} // namespace netstack::detail

bool netstack::configure(const std::string_view driver, const std::uint32_t number, const std::span<const char> settings)
{
	InterfaceSettings given;
	if (!detail::copy_from(settings, given) || given.prefix_length > 32) {
		return false;
	}
	return detail::interfaces->configure(driver, number, {.address = detail::address_of(given.address),
		.prefix_length = given.prefix_length, .gateway = detail::address_of(given.gateway)});
}

std::uint32_t netstack::send_udp(const std::string_view driver, const std::uint32_t number, const std::span<const char> route,
	const std::span<const char> payload)
{
	UdpRoute given;
	if (!detail::copy_from(route, given)) {
		return static_cast<std::uint32_t>(SendResult::BAD_ARGUMENTS);
	}
	auto *interface = detail::interfaces->find(driver, number);
	if (interface == nullptr) {
		return static_cast<std::uint32_t>(SendResult::NO_INTERFACE);
	}
	return static_cast<std::uint32_t>(transmit::udp_datagram(*interface, udp::Port{given.local_port},
		{detail::address_of(given.remote_address), udp::Port{given.remote_port}}, std::as_bytes(payload)));
}

namespace netstack::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<static_cast<bool (*)(std::string_view, std::uint32_t, std::span<const char>)>(
		netstack::configure)>("configure", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::string_view, std::uint32_t, std::span<const char>,
		std::span<const char>)>(netstack::send_udp)>("send_udp", qos::module_api::MODULES_ONLY),
};

} // namespace netstack::detail

QOS_MODULE("netstack", netstack::detail::EXPORTS, netstack::detail::init);
