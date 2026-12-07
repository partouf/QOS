// The ring 0 module netstack: IPv4 and UDP over the network devices of the
// module netdev (interface: qos/modules/netstack.h). This file is only the
// exports: it turns their plain types into the stack's and calls the
// layers, each in files of its own:
//
//   protocols (bytes in, bytes out; tested on the host): byte_order.h,
//     checksum, ipv4, udp, ethernet, arp, neighbours
//   settings_file: the text of etc/network.conf, line by line (host-tested)
//   configuration: that file read and applied when the module starts
//   interface: a device with its settings and neighbours; the table of them
//   link: Ethernet frames and ARP on an interface's device; received IPv4
//     goes up to deliver
//   deliver: a received IPv4 packet, as a UDP datagram, to its binding
//   ports: the bindings (interface, local port, maybe a remote) and what
//     each received
//   receiving: waiting for a datagram (polling the device)
//   transmit: a UDP datagram assembled and handed to the link
#include "configuration.h"
#include "deliver.h"
#include "interface.h"
#include "link.h"
#include "ports.h"
#include "receiving.h"
#include "transmit.h"
#include "qos/modules/netstack.h"
#include "qos/abi/module_api.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>

namespace netstack::detail {

// Made by init() (no global constructors in a module)
Interfaces *interfaces;
Ports *ports;

ipv4::Address address_of(const Address &address)
{
	return ipv4::Address{address.octets[0], address.octets[1], address.octets[2], address.octets[3]};
}

Address octets_of(const ipv4::Address address)
{
	return Address{{address.octet(0), address.octet(1), address.octet(2), address.octet(3)}};
}

udp::Endpoint endpoint_of(const Endpoint &endpoint)
{
	return udp::Endpoint{address_of(endpoint.address), udp::Port{endpoint.port}};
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

void receive_ipv4(Interface &interface, const std::span<const std::byte> packet)
{
	deliver::ipv4_packet(*ports, interface, packet);
}

std::uint32_t init(const qos::module_api::Environment &)
{
	interfaces = new Interfaces;
	ports = new Ports;
	link::set_ipv4_receiver(receive_ipv4);
	configuration::apply_settings_file(*interfaces);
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

bool netstack::interface(const std::string_view driver, const std::uint32_t number, const std::span<char> out)
{
	const auto settings = detail::interfaces->settings(driver, number);
	if (out.size() != sizeof(InterfaceInfo) || !settings) {
		return false;
	}
	const InterfaceInfo info{.address = detail::octets_of(settings->address), .prefix_length = settings->prefix_length,
		.gateway = detail::octets_of(settings->gateway), .has_device = detail::interfaces->find(driver, number) != nullptr};
	memcpy(out.data(), &info, sizeof(info));
	return true;
}

std::uint32_t netstack::bind(const std::string_view driver, const std::uint32_t number, const std::span<const char> setup)
{
	BindSetup given;
	auto *interface = detail::interfaces->find(driver, number);
	if (!detail::copy_from(setup, given) || interface == nullptr) {
		return static_cast<std::uint32_t>(Binding::NONE);
	}
	const auto remote = given.has_remote ? std::optional{detail::endpoint_of(given.remote)} : std::nullopt;
	return static_cast<std::uint32_t>(
		detail::ports->bind(*interface, udp::Port{given.local_port}, remote).value_or(Binding::NONE));
}

std::uint32_t netstack::local_port(const std::uint32_t binding)
{
	const auto bound = detail::ports->find(static_cast<Binding>(binding));
	return bound ? bound->port.value : 0;
}

bool netstack::unbind(const std::uint32_t binding)
{
	return detail::ports->unbind(static_cast<Binding>(binding));
}

std::uint32_t netstack::send_udp(const std::uint32_t binding, const std::span<const char> destination,
	const std::span<const char> payload)
{
	Endpoint given;
	const auto bound = detail::ports->find(static_cast<Binding>(binding));
	if (!detail::copy_from(destination, given) || !bound) {
		return static_cast<std::uint32_t>(SendResult::BAD_ARGUMENTS);
	}
	return static_cast<std::uint32_t>(
		transmit::udp_datagram(*bound->interface, bound->port, detail::endpoint_of(given), std::as_bytes(payload)));
}

std::uint32_t netstack::receive_udp(const std::uint32_t binding, const std::span<char> buffer, const std::span<char> info,
	const std::uint32_t timeout_ms)
{
	if (info.size() != sizeof(ReceivedInfo)) {
		return static_cast<std::uint32_t>(ReceiveResult::BAD_ARGUMENTS);
	}
	const auto datagram = receiving::wait_for_datagram(*detail::ports, static_cast<Binding>(binding), timeout_ms);
	if (!datagram) {
		return static_cast<std::uint32_t>(datagram.error());
	}
	const auto &payload = datagram->payload;
	const std::size_t copied = payload.size() < buffer.size() ? payload.size() : buffer.size();
	memcpy(buffer.data(), payload.data(), copied);
	const ReceivedInfo result{.size = static_cast<std::uint32_t>(copied),
		.source = {detail::octets_of(datagram->source.address), datagram->source.port.value},
		.truncated = copied < payload.size(), .reserved = 0};
	memcpy(info.data(), &result, sizeof(result));
	return static_cast<std::uint32_t>(ReceiveResult::RECEIVED);
}

namespace netstack::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<static_cast<bool (*)(std::string_view, std::uint32_t, std::span<const char>)>(
		netstack::configure)>("configure", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<bool (*)(std::string_view, std::uint32_t, std::span<char>)>(
		netstack::interface)>("interface"),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::string_view, std::uint32_t, std::span<const char>)>(
		netstack::bind)>("bind", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::uint32_t)>(netstack::local_port)>("local_port",
		qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t)>(netstack::unbind)>("unbind",
		qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::uint32_t, std::span<const char>, std::span<const char>)>(
		netstack::send_udp)>("send_udp", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::uint32_t, std::span<char>, std::span<char>, std::uint32_t)>(
		netstack::receive_udp)>("receive_udp", qos::module_api::MODULES_ONLY),
};

} // namespace netstack::detail

QOS_MODULE("netstack", netstack::detail::EXPORTS, netstack::detail::init);
