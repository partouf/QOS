#pragma once

// The interface of the module netstack (Src/modules/netstack/): IPv4 and UDP
// over the network devices of the module netdev. A device becomes an
// interface once configured (its address, prefix, gateway); then UDP
// datagrams can be sent through it: netstack finds the next hop's MAC
// address with ARP (waiting for the answer) and hands the frame to the
// device. Received frames are read from the device by whoever waits for
// something (an ARP answer, a datagram) and delivered: ARP to the link,
// UDP datagrams to the binding of their port (a queue each). Plain C++: it
// needs nothing from QOS. Modules only (netsockets
// gives programs sockets on top), except reading an interface's settings
// (bin/ifconfig). At start netstack reads the settings of every interface
// from etc/network.conf ("e1000 0 10.0.2.15/24 gateway 10.0.2.2" per line).
//
//   const auto binding = netstack::bind("e1000", 0, {.local_port = 0, .has_remote = false, .remote = {}});
//   netstack::send_udp(binding, {.address = {{10, 0, 2, 2}}, .port = 5555}, payload);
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

struct InterfaceSettings {
	Address address;
	std::uint8_t prefix_length;	// 24: 255.255.255.0
	Address gateway;		// for everything outside the prefix; 0.0.0.0: none
};
static_assert(sizeof(InterfaceSettings) == 9);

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
	std::uint16_t local_port;	// 0: a free one (49152 and up)
	bool has_remote;		// only datagrams from remote are received (a client)
	Endpoint remote;
};
static_assert(sizeof(BindSetup) == 10);

enum class SendResult : std::uint32_t {
	SENT,			// the device took it
	NO_INTERFACE,		// no such device, or not configured
	NO_ROUTE,		// outside the prefix and no gateway
	NO_NEIGHBOUR,		// the next hop didn't answer ARP in time
	TOO_BIG,		// more than fits in one frame
	DEVICE_REFUSED,		// the device didn't take the frame (its queue is full)
	BAD_ARGUMENTS,		// not an open binding, or a malformed endpoint
};

struct ReceivedInfo {
	std::uint32_t size;	// bytes copied into the buffer
	Endpoint source;
	bool truncated;		// the datagram was bigger than the buffer: the rest is lost
	std::uint8_t reserved;
};
static_assert(sizeof(ReceivedInfo) == 12);

enum class ReceiveResult : std::uint32_t {
	RECEIVED,
	TIMED_OUT,
	BAD_ARGUMENTS,		// not an open binding, or a malformed info span
};

constexpr std::uint32_t MAX_UDP_PAYLOAD = 1500 - 20 - 8;	// one Ethernet frame, no fragments

struct InterfaceInfo {
	Address address;
	std::uint8_t prefix_length;
	Address gateway;	// 0.0.0.0: none
	bool has_device;	// the device is registered (netdev)
};
static_assert(sizeof(InterfaceInfo) == 10);

// netstack::interface(driver, number, out) -> fills an InterfaceInfo (out
// exactly sizeof(InterfaceInfo) bytes) with that device's settings; false
// if it has none. Call the overload below.
bool interface(std::string_view driver, std::uint32_t number, std::span<char> out);

inline bool interface(const std::string_view driver, const std::uint32_t number, InterfaceInfo &info)
{
	return netstack::interface(driver, number, std::span<char>{reinterpret_cast<char *>(&info), sizeof(info)});
}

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

// netstack::bind(driver, number, setup) -> a new binding of that device's
// interface as a number (Binding::NONE: no interface, the port taken, no
// room). Call the overload below.
std::uint32_t bind(std::string_view driver, std::uint32_t number, std::span<const char> setup);

inline Binding bind(const std::string_view driver, const std::uint32_t number, const BindSetup &setup)
{
	return static_cast<Binding>(netstack::bind(driver, number,
		std::span<const char>{reinterpret_cast<const char *>(&setup), sizeof(setup)}));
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
// from the binding's interface and port to destination (exactly
// sizeof(Endpoint) bytes). Waits for ARP if the next hop's MAC isn't known
// yet (about a second at most). Call the overload below.
std::uint32_t send_udp(std::uint32_t binding, std::span<const char> destination, std::span<const char> payload);

inline SendResult send_udp(const Binding binding, const Endpoint &destination, const std::span<const std::byte> payload)
{
	return static_cast<SendResult>(netstack::send_udp(static_cast<std::uint32_t>(binding),
		std::span<const char>{reinterpret_cast<const char *>(&destination), sizeof(destination)},
		std::span<const char>{reinterpret_cast<const char *>(payload.data()), payload.size()}));
}

// netstack::receive_udp(binding, buffer, info, timeout_ms) -> a
// ReceiveResult as a number: the oldest datagram the binding received,
// copied into buffer, with info (exactly sizeof(ReceivedInfo) bytes) saying
// how much and from where. Waits up to timeout_ms for one (0: only what is
// there), reading the interface's device meanwhile (there are no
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
