// netdiag [NAME]: why the network doesn't work. From the card outwards: network
// cards and their drivers, cables, addresses, the gateway, looking up a name
// (NAME, else example.com); with NAME also a connection to its port 443.
// Stops at the first thing that has to be mended, and says what it is.
// Changes nothing. Exits with 0 when all of it works, else 1; 2 for wrong
// arguments.
#include "qos/modules/netdev.h"
#include "qos/modules/netstack.h"
#include "qos/modules/pci.h"
#include "qos/runtime/format.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

using namespace std::literals;

namespace netdiag::detail {

constexpr std::uint8_t NETWORK_CLASS = 0x02;
constexpr std::string_view LOOPBACK = "loopback";
constexpr std::string_view SOME_NAME = "example.com";
constexpr std::uint32_t PING_TIMEOUT = 1000;	// milliseconds
constexpr std::uint32_t PINGS = 3;

std::string text_of(const netstack::Address &address)
{
	const auto &octets = address.octets;
	return fmt::format("{}.{}.{}.{}", octets[0], octets[1], octets[2], octets[3]);
}

std::string name_of(const netdev::Device &port)
{
	return fmt::format("{} {}", port.driver_view(), port.number);
}

void good(const std::string_view what)
{
	qos::runtime::println("  ok    {}", what);
}

void note(const std::string_view what)
{
	qos::runtime::println("        {}", what);
}

bool bad(const std::string_view what, const std::string_view remedy)
{
	qos::runtime::println("  FAIL  {}\n        {}", what, remedy);
	return false;
}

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

bool has_cards(const std::vector<netdev::Device> &found)
{
	std::string cards;
	std::uint32_t count = 0;
	pci::Device card;
	for (std::uint32_t index = 0; pci::device(index, card); ++index) {
		if (card.class_code == NETWORK_CLASS) {
			cards += fmt::format("{}{:04X}:{:04X}", count == 0 ? "" : ", ", card.vendor, card.device);
			++count;
		}
	}
	if (count == 0 && found.empty()) {
		return bad("no network card in this machine", "One may be switched off in the BIOS setup.");
	}
	if (found.empty()) {
		return bad(fmt::format("no loaded driver for this machine's network cards ({})", cards),
			"The command hardware names the package with the driver, if QOS has one; hardware -m lists the cards it drives.");
	}
	good(fmt::format("{} network card{} with a driver", found.size(), found.size() == 1 ? "" : "s"));
	if (found.size() < count) {
		note(fmt::format("{} without one (all there are: {})", count - found.size(), cards));
	}
	return true;
}

bool has_link(const std::vector<netdev::Device> &found)
{
	for (const auto &port : found) {
		note(fmt::format("{}: {}", name_of(port), port.is_link_up ? "link up" : "no link: no cable, or the other end is off"));
	}
	return std::ranges::any_of(found, &netdev::Device::is_link_up) ? (good("a cable with something at the other end"), true)
		: bad("no card has a link", "Check the cable, try the machine's other ports, and look whether the switch or router is on.");
}

// A port with an address
struct Interface {
	netdev::Device port;
	netstack::InterfaceInfo info;
	std::string addresses;
};

std::vector<Interface> interfaces_of(const std::vector<netdev::Device> &found)
{
	std::vector<Interface> interfaces;
	for (const auto &port : found) {
		Interface interface{.port = port, .info = {}, .addresses = {}};
		if (!netstack::interface(port.driver_view(), port.number, interface.info)) {
			continue;
		}
		netstack::AddressInfo address;
		for (std::uint32_t i = 0; netstack::address(port.driver_view(), port.number, i, address); ++i) {
			interface.addresses += fmt::format("{}{}/{}", i == 0 ? "" : ", ", text_of(address.address), address.prefix_length);
		}
		interfaces.push_back(interface);
	}
	return interfaces;
}

// The interface to go on with: an address, a link and a gateway
std::optional<Interface> usable(const std::vector<Interface> &interfaces)
{
	for (const auto &interface : interfaces) {
		note(fmt::format("{}: {}{}", name_of(interface.port), interface.addresses,
			interface.info.has_gateway ? ", gateway " + text_of(interface.info.gateway) : ", no gateway"s));
	}
	if (interfaces.empty()) {
		bad("no card has an address", "etc/network.conf gives them; none of its lines is for a card that is there.");
		return std::nullopt;
	}
	const auto linked = std::ranges::find_if(interfaces, [](const Interface &one) { return one.port.is_link_up; });
	if (linked == interfaces.end()) {
		bad("the card with the address isn't the one with the cable", "Move the cable, or give the address to the other card.");
		return std::nullopt;
	}
	const auto found = std::ranges::find_if(interfaces,
		[](const Interface &one) { return one.port.is_link_up && one.info.has_gateway; });
	if (found == interfaces.end()) {
		bad("no gateway", "Only machines on the same network can be reached: the gateway is the router's address.");
		return std::nullopt;
	}
	good("an address and a gateway");
	return *found;
}

netstack::PingResult ping(const netstack::Address &address)
{
	auto result = netstack::PingResult::NO_ANSWER;
	for (std::uint32_t i = 0; i < PINGS && result != netstack::PingResult::ANSWERED; ++i) {
		result = netstack::ping(address, PING_TIMEOUT);
	}
	return result;
}

bool has_gateway(const Interface &interface)
{
	const auto driver = interface.port.driver_view();
	const auto gateway = text_of(interface.info.gateway);
	netstack::FrameCounts before{};
	netstack::FrameCounts after{};
	static_cast<void>(netstack::frames(driver, interface.port.number, before));
	const auto result = ping(interface.info.gateway);
	static_cast<void>(netstack::frames(driver, interface.port.number, after));
	switch (result) {
	case netstack::PingResult::ANSWERED:
		good(fmt::format("the gateway {} answers", gateway));
		return true;
	case netstack::PingResult::NO_ANSWER:
		good(fmt::format("the gateway {} is there (it doesn't answer pings; some don't)", gateway));
		return true;
	case netstack::PingResult::NO_ROUTE:
		return bad(fmt::format("the gateway {} isn't on this card's network ({})", gateway, interface.addresses),
			"The address, the number after its /, or the gateway is wrong.");
	default:
		break;
	}
	const auto sent = after.sent - before.sent;
	const auto received = after.received - before.received;
	const auto counts = fmt::format("the gateway {} doesn't answer ({} frames sent, {} not taken by the card, {} received meanwhile)",
		gateway, sent, after.refused - before.refused, received);
	if (sent == 0) {
		return bad(counts, "The card sends nothing: its driver doesn't work here.");
	}
	return after.received == 0 ? bad(counts, "Nothing was ever heard here: the wrong port, or the address or the gateway belongs to another network.")
		: bad(counts, "Others are heard, so the cable works: the address or the gateway belongs to another network.");
}

bool can_look_up(const std::string &name, const bool is_connecting)
{
	addrinfo hints{};
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_STREAM;
	addrinfo *found = nullptr;
	if (const int error = getaddrinfo(name.c_str(), "443", &hints, &found); error != 0) {
		return bad(fmt::format("looking up {}: {}", name, gai_strerror(error)),
			error == EAI_NONAME ? "There is no such name, or etc/resolv.conf names no nameserver."
				: "The nameserver in etc/resolv.conf doesn't answer, or the gateway lets nothing through.");
	}
	good(fmt::format("{} is looked up", name));
	bool is_connected = true;
	if (is_connecting) {
		const int fd = socket(AF_INET, SOCK_STREAM, 0);
		is_connected = fd >= 0 && connect(fd, found->ai_addr, found->ai_addrlen) == 0;
		const std::string why = is_connected ? "" : strerror(errno);
		if (fd >= 0) {
			close(fd);
		}
		if (is_connected) {
			good(fmt::format("{} takes connections (port 443)", name));
		} else {
			bad(fmt::format("connecting to {}, port 443: {}", name, why), "It is down, or something on the way stops it.");
		}
	}
	freeaddrinfo(found);
	return is_connected;
}

bool works(const std::optional<std::string_view> name)
{
	const auto found = ports();
	if (!has_cards(found) || !has_link(found)) {
		return false;
	}
	const auto interface = usable(interfaces_of(found));
	return interface && has_gateway(*interface) && can_look_up(std::string{name.value_or(SOME_NAME)}, name.has_value());
}

} // namespace netdiag::detail

int main()
{
	const auto arguments = qos::runtime::arguments();
	if (arguments.size() > 1 || (arguments.size() == 1 && arguments[0].starts_with('-'))) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: netdiag [NAME]");
		return 2;
	}
	const bool is_working = netdiag::detail::works(arguments.empty() ? std::nullopt : std::optional{arguments[0]});
	qos::runtime::println("{}", is_working ? "The network works." : "The network doesn't work yet.");
	return is_working ? 0 : 1;
}
