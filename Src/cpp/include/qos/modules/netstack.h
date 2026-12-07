#pragma once

// The interface of the module netstack (Src/modules/netstack/): IPv4 and UDP
// over the network devices of the module netdev. A device becomes an
// interface once configured (its address, prefix, gateway); then UDP
// datagrams can be sent through it: netstack finds the next hop's MAC
// address with ARP (waiting for the answer) and hands the frame to the
// device. Plain C++: it needs nothing from QOS. Modules only (netsockets
// gives programs sockets on top).
//
//   netstack::configure("e1000", 0, {.address = {10, 0, 2, 15}, .prefix_length = 24, .gateway = {10, 0, 2, 2}});
//   const auto result = netstack::send_udp("e1000", 0, {.local_port = 49152, .remote_port = 5555,
//       .remote_address = {10, 0, 2, 2}}, payload);

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace netstack {

struct Address {
	std::uint8_t octets[4];

	friend constexpr bool operator==(const Address &, const Address &) = default;
};

struct InterfaceSettings {
	Address address;
	std::uint8_t prefix_length;	// 24: 255.255.255.0
	Address gateway;		// for everything outside the prefix; 0.0.0.0: none
};
static_assert(sizeof(InterfaceSettings) == 9);

struct UdpRoute {
	std::uint16_t local_port;
	std::uint16_t remote_port;
	Address remote_address;
};
static_assert(sizeof(UdpRoute) == 8);

enum class SendResult : std::uint32_t {
	SENT,			// the device took it
	NO_INTERFACE,		// no such device, or not configured
	NO_ROUTE,		// outside the prefix and no gateway
	NO_NEIGHBOUR,		// the next hop didn't answer ARP in time
	TOO_BIG,		// more than fits in one frame
	DEVICE_REFUSED,		// the device didn't take the frame (its queue is full)
	BAD_ARGUMENTS,		// a route that isn't sizeof(UdpRoute) bytes
};

constexpr std::uint32_t MAX_UDP_PAYLOAD = 1500 - 20 - 8;	// one Ethernet frame, no fragments

// netstack::configure(driver, number, settings) -> whether that device (of
// the module netdev) is now an interface with these settings (exactly
// sizeof(InterfaceSettings) bytes; again: new settings). Call the overload
// below.
bool configure(std::string_view driver, std::uint32_t number, std::span<const char> settings);

inline bool configure(const std::string_view driver, const std::uint32_t number, const InterfaceSettings &settings)
{
	return netstack::configure(driver, number,
		std::span<const char>{reinterpret_cast<const char *>(&settings), sizeof(settings)});
}

// netstack::send_udp(driver, number, route, payload) -> a SendResult as a
// number: the payload (at most MAX_UDP_PAYLOAD bytes) as one UDP datagram
// from the interface's address and route's local port to its remote
// address and port. Waits for ARP if the next hop's MAC isn't known yet
// (about a second at most). Call the overload below.
std::uint32_t send_udp(std::string_view driver, std::uint32_t number, std::span<const char> route,
	std::span<const char> payload);

inline SendResult send_udp(const std::string_view driver, const std::uint32_t number, const UdpRoute &route,
	const std::span<const std::byte> payload)
{
	return static_cast<SendResult>(netstack::send_udp(driver, number,
		std::span<const char>{reinterpret_cast<const char *>(&route), sizeof(route)},
		std::span<const char>{reinterpret_cast<const char *>(payload.data()), payload.size()}));
}

} // namespace netstack
