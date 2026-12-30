#include "network.h"

#include "network_text.h"
#include "questions.h"
#include "running.h"

#include "../mount/saving.h"

#include "qos/modules/netdev.h"
#include "qos/modules/netstack.h"
#include "qos/modules/programs.h"
#include "qos/runtime/format.h"
#include "qos/runtime/print.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using namespace std::literals;

namespace installer::network::detail {

constexpr std::string_view NETWORK_CONF = "etc/network.conf";
constexpr std::string_view RESOLV_CONF = "etc/resolv.conf";
constexpr std::string_view LOOPBACK = "loopback";

std::vector<netdev::Device> ports()
{
	std::vector<netdev::Device> found;
	netdev::Device port;
	for (std::uint32_t index = 0; netdev::device(index, port); ++index) {
		if (port.driver_view() != LOOPBACK) {
			found.push_back(port);
		}
	}
	return found;
}

void show(const std::vector<netdev::Device> &found)
{
	qos::runtime::println("Network ports:");
	for (std::size_t i = 0; i < found.size(); ++i) {
		const auto &mac = found[i].mac;
		qos::runtime::println("  {}: {} {}, {:02X}:{:02X}:{:02X}:{:02X}:{:02X}:{:02X}, {}", i + 1, found[i].driver_view(), found[i].number,
			mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], found[i].is_link_up ? "link up" : "no link (no cable?)");
	}
}

std::optional<netdev::Device> ask_port(const std::vector<netdev::Device> &found)
{
	const auto linked = std::ranges::find_if(found, &netdev::Device::is_link_up);
	const auto proposed = linked == found.end() ? 0 : linked - found.begin();
	for (;;) {
		const auto answer = questions::line("Port"sv, std::to_string(proposed + 1));
		if (!answer) {
			return std::nullopt;
		}
		for (std::size_t i = 0; i < found.size(); ++i) {
			if (*answer == std::to_string(i + 1)) {
				return found[i];
			}
		}
	}
}

// before: what was typed the last time, as the proposal
std::optional<network_text::AddressOnNetwork> ask_address(const std::optional<network_text::Settings> &before)
{
	const auto proposal = before ? fmt::format("{}/{}", network_text::text_of(before->address.address), before->address.prefix_length) : ""s;
	for (;;) {
		const auto answer = questions::line("This machine's address, such as 192.168.1.20/24"sv, proposal);
		if (!answer) {
			return std::nullopt;
		}
		if (const auto address = network_text::address_in(*answer)) {
			return address;
		}
		qos::runtime::println("An address is four numbers up to 255 with dots, then / and how many bits are the network's:\n"
			"24 for a mask of 255.255.255.0, 16 for 255.255.0.0.");
	}
}

std::optional<netstack::ipv4::Address> ask_host(const std::string_view question, const netstack::ipv4::Address proposal)
{
	for (;;) {
		const auto answer = questions::line(question, network_text::text_of(proposal));
		if (!answer) {
			return std::nullopt;
		}
		if (const auto address = netstack::ipv4::parse_address(*answer)) {
			return address;
		}
		qos::runtime::println("An address is four numbers up to 255 with dots.");
	}
}

std::optional<netstack::ipv4::Address> ask_gateway(const network_text::AddressOnNetwork &address,
	const std::optional<network_text::Settings> &before)
{
	const bool is_kept = before && network_text::is_on_network(address, before->gateway);
	for (;;) {
		const auto gateway = ask_host("Gateway (the router)"sv, is_kept ? before->gateway : network_text::first_of(address));
		if (!gateway || (network_text::is_on_network(address, *gateway) && *gateway != address.address)) {
			return gateway;
		}
		qos::runtime::println("The gateway has to be another machine on the network of {}/{}.", network_text::text_of(address.address),
			address.prefix_length);
	}
}

std::optional<network_text::Settings> ask(const std::vector<netdev::Device> &found, const std::optional<network_text::Settings> &before)
{
	const auto port = ask_port(found);
	const auto address = port ? ask_address(before) : std::nullopt;
	const auto gateway = address ? ask_gateway(*address, before) : std::nullopt;
	const auto nameserver = gateway ? ask_host("Nameserver"sv, before && before->nameserver != before->gateway ? before->nameserver : *gateway)
		: std::nullopt;
	if (!nameserver) {
		return std::nullopt;
	}
	return network_text::Settings{std::string{port->driver_view()}, port->number, *address, *gateway, *nameserver};
}

bool use(const network_text::Settings &settings)
{
	if (!saving::replace(NETWORK_CONF, network_text::network_conf(settings))
		|| !saving::replace(RESOLV_CONF, network_text::resolv_conf(settings)) || !netstack::read_settings()) {
		qos::runtime::println("installer: /{} or /{} can't be used", NETWORK_CONF, RESOLV_CONF);
		return false;
	}
	return true;
}

bool is_working()
{
	qos::runtime::println("");
	return running::ran("bin/netdiag"sv, {}, programs::CLEARANCE_USERS);
}

} // namespace installer::network::detail

namespace installer::network {

bool set_up()
{
	std::optional<network_text::Settings> settings;
	for (;;) {
		const auto found = detail::ports();	// (again each time: a cable may have been plugged in)
		if (found.empty()) {
			static_cast<void>(detail::is_working());
			return false;
		}
		detail::show(found);
		settings = detail::ask(found, settings);
		if (!settings) {
			return false;
		}
		if (detail::use(*settings) && detail::is_working()) {
			return true;
		}
		qos::runtime::println("Once more; Enter keeps what you typed.\n");
	}
}

} // namespace installer::network
