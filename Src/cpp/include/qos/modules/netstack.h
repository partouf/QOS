#pragma once

// The interface of the module netstack (Src/modules/netstack/): IPv4, UDP
// and TCP (below the UDP part) over the network devices of the module
// netdev. A device is an interface once etc/network.conf gives it
// addresses ("e1000 0 10.0.2.15/24 gateway 10.0.2.2" per line; several
// lines, several addresses). UDP goes through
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
#include <expected>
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
[[nodiscard]] bool interface(std::string_view driver, std::uint32_t number, std::span<char> out);

[[nodiscard]] inline bool interface(const std::string_view driver, const std::uint32_t number, InterfaceInfo &info)
{
	return netstack::interface(driver, number, std::span<char>{reinterpret_cast<char *>(&info), sizeof(info)});
}

// netstack::address(driver, number, index, out) -> fills an
// AddressInfo (out exactly sizeof(AddressInfo) bytes) with that device's
// index-th address; false past the last. Call the overload below.
[[nodiscard]] bool address(std::string_view driver, std::uint32_t number, std::uint32_t index, std::span<char> out);

[[nodiscard]] inline bool address(const std::string_view driver, const std::uint32_t number, const std::uint32_t index,
	AddressInfo &info)
{
	return netstack::address(driver, number, index,
		std::span<char>{reinterpret_cast<char *>(&info), sizeof(info)});
}

// netstack::bind(setup) -> a new binding as a number (Binding::NONE: the
// local address on no interface, the port taken, no room). Call the
// overload below.
[[nodiscard]] std::uint32_t bind(std::span<const char> setup);

[[nodiscard]] inline Binding bind(const BindSetup &setup)
{
	return static_cast<Binding>(netstack::bind(std::span<const char>{reinterpret_cast<const char *>(&setup), sizeof(setup)}));
}

// netstack::local_port(binding) -> the binding's port, 0 if it isn't one
[[nodiscard]] std::uint32_t local_port(std::uint32_t binding);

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
[[nodiscard]] std::uint32_t send_udp(std::uint32_t binding, std::span<const char> destination, std::span<const char> payload);

[[nodiscard]] inline SendResult send_udp(const Binding binding, const Destination &destination, const std::span<const std::byte> payload)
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
[[nodiscard]] std::uint32_t receive_udp(std::uint32_t binding, std::span<char> buffer, std::span<char> info, std::uint32_t timeout_ms);

[[nodiscard]] inline ReceiveResult receive_udp(const Binding binding, const std::span<std::byte> buffer, ReceivedInfo &info,
	const std::uint32_t timeout_ms)
{
	return static_cast<ReceiveResult>(netstack::receive_udp(static_cast<std::uint32_t>(binding),
		std::span<char>{reinterpret_cast<char *>(buffer.data()), buffer.size()},
		std::span<char>{reinterpret_cast<char *>(&info), sizeof(info)}, timeout_ms));
}

// TCP (RFC 9293): connections are reliable byte streams between two
// endpoints. A listener on a local endpoint takes connections (tcp_accept
// hands out each finished handshake); tcp_connect opens one. A
// connection's number holds its slot and a generation, so the number of a
// closed connection never reaches the next one in its slot. Every call
// that waits does the stack's work meanwhile (reading the devices, sending
// what is due, the timers); with nobody calling, nothing moves. Every
// number TCP tunes is in etc/tcp.conf (tcp_settings shows them). The
// program that opens a connection or listener owns it: when it ends, its
// connections are reset and its listeners closed. Modules only (netsockets
// gives programs stream sockets on top), except tcp_settings.

enum class Connection : std::uint32_t {
	NONE = 0xFFFFFFFF,
};

enum class Listener : std::uint32_t {
	NONE = 0xFFFFFFFF,
};

enum class TcpError : std::uint32_t {
	TIMED_OUT,		// the wait ran out (nothing happened yet: try again)
	NO_CONNECTION,		// not an open connection or listener (closed already, or never)
	RESET,			// the peer reset the connection
	REFUSED,		// connecting: the peer answered with a reset (nobody listens there)
	GAVE_UP,		// the peer stopped answering (retransmissions or the handshake timed out)
	ABORTED,		// this side reset it (closed with unread data, data after closing)
	NO_INTERFACE,		// the local address is on no interface, or there is none
	NO_ROUTE,
	NO_NEIGHBOUR,		// the next hop didn't answer ARP
	ADDRESS_IN_USE,		// the local port is taken (a listener, or the same connection)
	NO_ROOM,		// every slot, listener or free port is in use
	BAD_ARGUMENTS,
};

struct ListenSetup {
	Endpoint local;			// address 0.0.0.0: every address of this host; the port isn't 0
	std::uint16_t backlog;		// finished handshakes kept until accepted; 0: default_backlog
	std::uint32_t send_buffer;	// bytes per accepted connection; 0: send_buffer of etc/tcp.conf
	std::uint32_t receive_buffer;	// 0: receive_buffer of etc/tcp.conf
};
static_assert(sizeof(ListenSetup) == 16);

struct ConnectSetup {
	Endpoint remote;
	Endpoint local;			// address 0.0.0.0: the route's; port 0: a free one (49152 and up)
	std::uint32_t send_buffer;	// 0: etc/tcp.conf's
	std::uint32_t receive_buffer;	// 0: etc/tcp.conf's
	std::uint32_t timeout_ms;	// for the handshake; 0: connect_timeout of etc/tcp.conf
};
static_assert(sizeof(ConnectSetup) == 24);

struct ConnectionInfo {
	Connection connection;
	Endpoint local;
	Endpoint remote;
};
static_assert(sizeof(ConnectionInfo) == 16);

struct TransferInfo {
	std::uint32_t size;	// bytes taken (tcp_send) or read (tcp_receive: 0 is the end of the stream)
};

// The settings TCP uses (etc/tcp.conf, Docs/Tcp.md: times in milliseconds,
// sizes in bytes), in the file's order
struct TcpSettingsInfo {
	std::uint32_t connect_timeout;
	std::uint32_t syn_retries;
	std::uint32_t handshake_timeout;
	std::uint32_t initial_rto;
	std::uint32_t min_rto;
	std::uint32_t max_rto;
	std::uint32_t syn_retry_rto;
	std::uint32_t retransmit_timeout;
	std::uint32_t retransmit_warn;
	std::uint32_t initial_window;
	std::uint32_t mss;
	std::uint32_t default_peer_mss;
	std::uint32_t ack_every;
	std::uint32_t duplicate_acks;
	std::uint32_t send_buffer;
	std::uint32_t receive_buffer;
	std::uint32_t zero_window_probe;
	std::uint32_t time_wait;
	std::uint32_t max_connections;
	std::uint32_t default_backlog;
};
static_assert(sizeof(TcpSettingsInfo) == 80);

// netstack::tcp_listen(setup) -> a new listener as a number (Listener::NONE:
// port 0, the address isn't this host's, the port is taken, no room). Call
// the overload below.
[[nodiscard]] std::uint32_t tcp_listen(std::span<const char> setup);

[[nodiscard]] inline Listener tcp_listen(const ListenSetup &setup)
{
	return static_cast<Listener>(netstack::tcp_listen(std::span<const char>{reinterpret_cast<const char *>(&setup),
		sizeof(setup)}));
}

// netstack::tcp_unlisten(listener) -> whether it was a listener (now closed:
// the handshakes it kept are reset)
bool tcp_unlisten(std::uint32_t listener);

inline bool tcp_unlisten(const Listener listener)
{
	return netstack::tcp_unlisten(static_cast<std::uint32_t>(listener));
}

// netstack::tcp_accept(listener, info, timeout_ms) -> 0 with the oldest
// finished handshake in info (exactly sizeof(ConnectionInfo) bytes), else a
// TcpError + 1 (TIMED_OUT: none within timeout_ms; 0: only what is there).
// Call the overload below.
[[nodiscard]] std::uint32_t tcp_accept(std::uint32_t listener, std::span<char> info, std::uint32_t timeout_ms);

[[nodiscard]] inline std::expected<ConnectionInfo, TcpError> tcp_accept(const Listener listener, const std::uint32_t timeout_ms)
{
	ConnectionInfo info{};
	const auto result = netstack::tcp_accept(static_cast<std::uint32_t>(listener),
		std::span<char>{reinterpret_cast<char *>(&info), sizeof(info)}, timeout_ms);
	if (result != 0) {
		return std::unexpected(static_cast<TcpError>(result - 1));
	}
	return info;
}

// netstack::tcp_connect(setup, info) -> 0 once the connection is
// established (info: exactly sizeof(ConnectionInfo) bytes), else a TcpError
// + 1 (REFUSED, GAVE_UP after the timeout, ...). Waits for ARP and the
// handshake. Call the overload below.
[[nodiscard]] std::uint32_t tcp_connect(std::span<const char> setup, std::span<char> info);

[[nodiscard]] inline std::expected<ConnectionInfo, TcpError> tcp_connect(const ConnectSetup &setup)
{
	ConnectionInfo info{};
	const auto result = netstack::tcp_connect(std::span<const char>{reinterpret_cast<const char *>(&setup), sizeof(setup)},
		std::span<char>{reinterpret_cast<char *>(&info), sizeof(info)});
	if (result != 0) {
		return std::unexpected(static_cast<TcpError>(result - 1));
	}
	return info;
}

// netstack::tcp_send(connection, data, info, timeout_ms) -> 0 when some of
// data was taken (info.size bytes: as much as the send buffer had room
// for), else a TcpError + 1 (TIMED_OUT: no room within timeout_ms). Taken
// data is sent as the window allows; tcp_close sends what is left. Call
// the overload below.
[[nodiscard]] std::uint32_t tcp_send(std::uint32_t connection, std::span<const char> data, std::span<char> info, std::uint32_t timeout_ms);

inline std::expected<std::uint32_t, TcpError> tcp_send(const Connection connection, const std::span<const std::byte> data,
	const std::uint32_t timeout_ms)
{
	TransferInfo info{};
	const auto result = netstack::tcp_send(static_cast<std::uint32_t>(connection),
		std::span<const char>{reinterpret_cast<const char *>(data.data()), data.size()},
		std::span<char>{reinterpret_cast<char *>(&info), sizeof(info)}, timeout_ms);
	if (result != 0) {
		return std::unexpected(static_cast<TcpError>(result - 1));
	}
	return info.size;
}

// netstack::tcp_receive(connection, buffer, info, timeout_ms) -> 0 with
// info.size bytes read into buffer (0: the peer closed, nothing more
// comes), else a TcpError + 1 (TIMED_OUT: nothing within timeout_ms). Call
// the overload below.
[[nodiscard]] std::uint32_t tcp_receive(std::uint32_t connection, std::span<char> buffer, std::span<char> info, std::uint32_t timeout_ms);

inline std::expected<std::uint32_t, TcpError> tcp_receive(const Connection connection, const std::span<std::byte> buffer,
	const std::uint32_t timeout_ms)
{
	TransferInfo info{};
	const auto result = netstack::tcp_receive(static_cast<std::uint32_t>(connection),
		std::span<char>{reinterpret_cast<char *>(buffer.data()), buffer.size()},
		std::span<char>{reinterpret_cast<char *>(&info), sizeof(info)}, timeout_ms);
	if (result != 0) {
		return std::unexpected(static_cast<TcpError>(result - 1));
	}
	return info.size;
}

// netstack::tcp_close(connection) -> whether it was open: it closes in
// order (what was sent still goes, then a FIN) and the number is no longer
// valid; with unread data it is reset instead (RFC 2525).
// netstack::tcp_abort(connection) -> the same, but a reset at once.
bool tcp_close(std::uint32_t connection);
bool tcp_abort(std::uint32_t connection);

inline bool tcp_close(const Connection connection)
{
	return netstack::tcp_close(static_cast<std::uint32_t>(connection));
}

inline bool tcp_abort(const Connection connection)
{
	return netstack::tcp_abort(static_cast<std::uint32_t>(connection));
}

// netstack::tcp_settings(out) -> fills a TcpSettingsInfo (out exactly its
// size); false if out isn't. Open to programs. Call the overload below.
[[nodiscard]] bool tcp_settings(std::span<char> out);

[[nodiscard]] inline bool tcp_settings(TcpSettingsInfo &info)
{
	return netstack::tcp_settings(std::span<char>{reinterpret_cast<char *>(&info), sizeof(info)});
}

} // namespace netstack
