#pragma once

// The interface of the module netstack (Src/modules/netstack/): IPv4 and UDP
// over the network devices of the module netdev. A device is an interface
// once etc/network.conf gives it addresses ("e1000 0 10.0.2.15/24 gateway
// 10.0.2.2" per line; several lines, several addresses). UDP goes through
// bindings: a local address (or any) and port. Sending picks the interface
// and source address by route, finds the next hop's MAC address with ARP
// (waiting for the answer) and hands the frame to the device. Received
// frames are read from the devices by whoever waits for something (an ARP
// answer, a datagram) and delivered: ARP to the link, UDP datagrams to the
// binding of their address and port (a queue each). Plain C++: it needs
// nothing from QOS. Modules only (netsockets gives programs sockets on
// top), except reading the interfaces' settings (bin/ifconfig).
//
//   const auto binding = netstack::bind({.local = {}, .has_remote = false, .remote = {}});	// any address, a free port
//   netstack::send_udp(binding, {.to = {.address = {{10, 0, 2, 2}}, .port = 5555}, .from = {}}, payload);
//   netstack::ReceivedInfo info;
//   if (netstack::receive_udp(binding, buffer, info, 1000) == netstack::ReceiveResult::RECEIVED) { ... }
//   netstack::unbind(binding);

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace netstack {

struct Address {
	std::uint8_t octets[4];

	friend constexpr bool operator==(const Address &, const Address &) = default;
};

struct Endpoint {
	Address address;
	std::uint16_t port;
};
static_assert(sizeof(Endpoint) == 6);

// A local UDP port bound on an interface: what datagrams are sent from and
// received on
enum class Binding : std::uint32_t {
	NONE = 0xFFFFFFFF,
};

struct BindSetup {
	Endpoint local;		// address 0.0.0.0: any (every address of every interface); port 0: a free one (49152 and up)
	bool has_remote;	// only datagrams from remote are received (a client)
	std::uint8_t reserved;
	Endpoint remote;
};
static_assert(sizeof(BindSetup) == 14);

enum class SendResult : std::uint32_t {
	SENT,			// the device took it
	NO_INTERFACE,		// the bound address is on no interface, or there is none
	NO_ROUTE,		// outside the prefix and no gateway
	NO_NEIGHBOUR,		// the next hop didn't answer ARP in time
	TOO_BIG,		// more than fits in one frame
	DEVICE_REFUSED,		// the device didn't take the frame (its queue is full)
	BAD_ARGUMENTS,		// not an open binding, or a malformed endpoint
};

struct ReceivedInfo {
	std::uint32_t size;	// bytes copied into the buffer
	Endpoint source;
	Address local;		// the address it was sent to (a broadcast address, maybe): answer from here
	bool truncated;		// the datagram was bigger than the buffer: the rest is lost
	std::uint8_t reserved;
};
static_assert(sizeof(ReceivedInfo) == 16);

// Where a datagram goes, and from which local address (0.0.0.0: the
// binding's, or for a binding to any the one the route takes)
struct Destination {
	Endpoint to;
	Address from;
};
static_assert(sizeof(Destination) == 10);

enum class ReceiveResult : std::uint32_t {
	RECEIVED,
	TIMED_OUT,
	BAD_ARGUMENTS,		// not an open binding, or a malformed info span
};

constexpr std::uint32_t MAX_UDP_PAYLOAD = 1500 - 20 - 8;	// one Ethernet frame, no fragments

struct InterfaceInfo {
	Address gateway;		// valid with has_gateway
	bool has_gateway;
	bool has_device;		// the device is registered (netdev)
	std::uint8_t address_count;
	std::uint8_t reserved;
};
static_assert(sizeof(InterfaceInfo) == 8);

struct AddressInfo {
	Address address;
	std::uint8_t prefix_length;	// 24: 255.255.255.0
};
static_assert(sizeof(AddressInfo) == 5);

// netstack::interface(driver, number, out) -> fills an InterfaceInfo (out
// exactly sizeof(InterfaceInfo) bytes) for that device; false if it has no
// settings. Call the overload below.
bool interface(std::string_view driver, std::uint32_t number, std::span<char> out);

inline bool interface(const std::string_view driver, const std::uint32_t number, InterfaceInfo &info)
{
	return netstack::interface(driver, number, std::span<char>{reinterpret_cast<char *>(&info), sizeof(info)});
}

// netstack::address(driver, number, index, out) -> fills an
// AddressInfo (out exactly sizeof(AddressInfo) bytes) with that device's
// index-th address; false past the last. Call the overload below.
bool address(std::string_view driver, std::uint32_t number, std::uint32_t index, std::span<char> out);

inline bool address(const std::string_view driver, const std::uint32_t number, const std::uint32_t index,
	AddressInfo &info)
{
	return netstack::address(driver, number, index,
		std::span<char>{reinterpret_cast<char *>(&info), sizeof(info)});
}

// netstack::bind(setup) -> a new binding as a number (Binding::NONE: the
// local address on no interface, the port taken, no room). Call the
// overload below.
std::uint32_t bind(std::span<const char> setup);

inline Binding bind(const BindSetup &setup)
{
	return static_cast<Binding>(netstack::bind(std::span<const char>{reinterpret_cast<const char *>(&setup), sizeof(setup)}));
}

// netstack::local_port(binding) -> the binding's port, 0 if it isn't one
std::uint32_t local_port(std::uint32_t binding);

inline std::uint16_t local_port(const Binding binding)
{
	return static_cast<std::uint16_t>(netstack::local_port(static_cast<std::uint32_t>(binding)));
}

// netstack::unbind(binding) -> whether it was bound (now no longer: what
// it had received is dropped)
bool unbind(std::uint32_t binding);

inline bool unbind(const Binding binding)
{
	return netstack::unbind(static_cast<std::uint32_t>(binding));
}

// netstack::send_udp(binding, destination, payload) -> a SendResult as a
// number: the payload (at most MAX_UDP_PAYLOAD bytes) as one UDP datagram
// from the binding's port to destination (exactly sizeof(Destination)
// bytes): from its from address if it names one (the binding's own, or for
// a binding to any one of this host's: BAD_ARGUMENTS otherwise; one of its
// networks' broadcast addresses, as ReceivedInfo::local has it for a
// broadcast, counts as naming none), else from
// the binding's address, else from the address of the interface the route
// takes. Waits for ARP if the next hop's MAC isn't known yet (about a
// second at most). Call the overload below.
std::uint32_t send_udp(std::uint32_t binding, std::span<const char> destination, std::span<const char> payload);

inline SendResult send_udp(const Binding binding, const Destination &destination, const std::span<const std::byte> payload)
{
	return static_cast<SendResult>(netstack::send_udp(static_cast<std::uint32_t>(binding),
		std::span<const char>{reinterpret_cast<const char *>(&destination), sizeof(destination)},
		std::span<const char>{reinterpret_cast<const char *>(payload.data()), payload.size()}));
}

// netstack::receive_udp(binding, buffer, info, timeout_ms) -> a
// ReceiveResult as a number: the oldest datagram the binding received,
// copied into buffer, with info (exactly sizeof(ReceivedInfo) bytes) saying
// how much and from where. Waits up to timeout_ms for one (0: only what is
// there), reading the interfaces' devices meanwhile (there are no
// interrupts yet: what arrives while nobody reads waits in the card, a few
// dozen frames). Call the overload below.
std::uint32_t receive_udp(std::uint32_t binding, std::span<char> buffer, std::span<char> info, std::uint32_t timeout_ms);

inline ReceiveResult receive_udp(const Binding binding, const std::span<std::byte> buffer, ReceivedInfo &info,
	const std::uint32_t timeout_ms)
{
	return static_cast<ReceiveResult>(netstack::receive_udp(static_cast<std::uint32_t>(binding),
		std::span<char>{reinterpret_cast<char *>(buffer.data()), buffer.size()},
		std::span<char>{reinterpret_cast<char *>(&info), sizeof(info)}, timeout_ms));
}

} // namespace netstack
