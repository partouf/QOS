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
// top), except the interfaces' settings (bin/ifconfig) and what tells
// whether the network works (bin/netdiag).
//
//   const auto binding = netstack::bind({.local = {}, .has_remote = false, .remote = {}});	// any address, a free port
//   netstack::send_udp(binding, {.to = {.address = {{10, 0, 2, 2}}, .port = 5555}, .from = {}}, payload);
//   netstack::ReceivedInfo info;
//   if (netstack::receive_udp(binding, buffer, info, 1000) == netstack::ReceiveResult::RECEIVED) { ... }
//   netstack::unbind(binding);

#include "qos/modules/sockets.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>

namespace netstack {

// The shared address types and handles (qos/modules/sockets.h), as netstack names them
using Address = sockets::Address;
using Endpoint = sockets::Endpoint;

// A local UDP port bound on an interface: what datagrams are sent from and
// received on
using Binding = sockets::Datagram;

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

// netstack::read_settings() -> whether etc/network.conf was there and all
// of it could be used: its addresses take the place of the ones there are
// now, without a restart (dmesg says what was wrong with a line). What is open on an address
// that goes gets no more answers. Clearances 0 to 3.
[[nodiscard]] bool read_settings();

// Frames since QOS started, of an interface that has settings
struct FrameCounts {
	std::uint32_t sent;	// taken by the card
	std::uint32_t refused;	// not taken: its queue was full
	std::uint32_t received;	// of any kind, for whomever
};
static_assert(sizeof(FrameCounts) == 12);

// netstack::frames(driver, number, out) -> fills a FrameCounts (out exactly
// its size); false if that device has no settings or isn't there. Call the
// overload below.
[[nodiscard]] bool frames(std::string_view driver, std::uint32_t number, std::span<char> out);

[[nodiscard]] inline bool frames(const std::string_view driver, const std::uint32_t number, FrameCounts &counts)
{
	return netstack::frames(driver, number, std::span<char>{reinterpret_cast<char *>(&counts), sizeof(counts)});
}

enum class PingResult : std::uint32_t {
	ANSWERED,
	NO_ANSWER,		// sent; nothing within timeout_ms
	NO_INTERFACE,
	NO_ROUTE,		// on no network of this host's, and no gateway
	NO_NEIGHBOUR,		// the next hop (the gateway, or the host itself) didn't answer ARP
	NOT_SENT,		// the card's queue is full
	BAD_ARGUMENTS,
};

// netstack::ping(address, timeout_ms) -> one ICMP echo request to address
// (exactly sizeof(Address) bytes), waiting for its answer. Finding the next
// hop with ARP takes up to a second more. Open to programs. Call the
// overload below.
[[nodiscard]] PingResult ping(std::span<const char> address, std::uint32_t timeout_ms);

[[nodiscard]] inline PingResult ping(const Address &address, const std::uint32_t timeout_ms)
{
	return netstack::ping(std::span<const char>{reinterpret_cast<const char *>(&address), sizeof(address)}, timeout_ms);
}

// netstack::bind(setup) -> a new binding (Binding::NONE: the local address
// on no interface, the port taken, no room). Call the overload below.
[[nodiscard]] Binding bind(std::span<const char> setup);

[[nodiscard]] inline Binding bind(const BindSetup &setup)
{
	return netstack::bind(std::span<const char>{reinterpret_cast<const char *>(&setup), sizeof(setup)});
}

// netstack::local_port(binding) -> the binding's port, 0 if it isn't one
[[nodiscard]] std::uint16_t local_port(Binding binding);

// netstack::unbind(binding) -> whether it was bound (now no longer: what
// it had received is dropped)
bool unbind(Binding binding);

// netstack::send_udp(binding, destination, payload) -> the payload (at most MAX_UDP_PAYLOAD bytes) as one UDP datagram
// from the binding's port to destination (exactly sizeof(Destination)
// bytes): from its from address if it names one (the binding's own, or for
// a binding to any one of this host's: BAD_ARGUMENTS otherwise; one of its
// networks' broadcast addresses, as ReceivedInfo::local has it for a
// broadcast, counts as naming none), else from
// the binding's address, else from the address of the interface the route
// takes. Waits for ARP if the next hop's MAC isn't known yet (about a
// second at most). Call the overload below.
[[nodiscard]] SendResult send_udp(Binding binding, std::span<const char> destination, std::span<const std::byte> payload);

[[nodiscard]] inline SendResult send_udp(const Binding binding, const Destination &destination, const std::span<const std::byte> payload)
{
	return netstack::send_udp(binding, std::span<const char>{reinterpret_cast<const char *>(&destination), sizeof(destination)},
		payload);
}

// netstack::receive_udp(binding, buffer, info, timeout_ms) -> the oldest
// datagram the binding received,
// copied into buffer, with info (exactly sizeof(ReceivedInfo) bytes) saying
// how much and from where. Waits up to timeout_ms for one (0: only what is
// there) without using its core: woken when one arrives (the boot
// processor reads the cards, at once after a card's interrupt, else at
// every tick). Call the overload below.
[[nodiscard]] ReceiveResult receive_udp(Binding binding, std::span<std::byte> buffer, std::span<char> info, std::uint32_t timeout_ms);

[[nodiscard]] inline ReceiveResult receive_udp(const Binding binding, const std::span<std::byte> buffer, ReceivedInfo &info,
	const std::uint32_t timeout_ms)
{
	return netstack::receive_udp(binding, buffer, std::span<char>{reinterpret_cast<char *>(&info), sizeof(info)}, timeout_ms);
}

// TCP (RFC 9293): connections are reliable byte streams between two
// endpoints. A listener on a local endpoint takes connections (tcp_accept
// hands out each finished handshake); tcp_connect opens one. A
// connection's number holds its slot and a generation, so the number of a
// closed connection never reaches the next one in its slot. The stack's
// work (reading the devices, sending what is due, the timers) is done by
// the boot processor's background work (at once after a card's interrupt,
// else at every tick) and by every call; a call that waits is woken when
// its connection or listener changes. Every
// number TCP tunes is in etc/tcp.conf (tcp_settings shows them). The
// program that opens a connection or listener owns it: when it ends, its
// connections are reset and its listeners closed. Modules only (netsockets
// gives programs stream sockets on top), except tcp_settings.

using Connection = sockets::Stream;

using Listener = sockets::Listener;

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

// netstack::tcp_listen(setup, listener) -> 0 with a new listener in
// listener (exactly sizeof(Listener) bytes), else a TcpError + 1
// (NO_INTERFACE: the address isn't this host's; ADDRESS_IN_USE: the port
// is taken; NO_ROOM; BAD_ARGUMENTS: port 0, ...). Call the overload below.
[[nodiscard]] std::uint32_t tcp_listen(std::span<const char> setup, std::span<char> listener);

[[nodiscard]] std::expected<Listener, TcpError> tcp_listen(const ListenSetup &setup);

// netstack::tcp_unlisten(listener) -> whether it was a listener (now closed:
// the handshakes it kept are reset)
bool tcp_unlisten(Listener listener);

// netstack::tcp_accept(listener, info, timeout_ms) -> 0 with the oldest
// finished handshake in info (exactly sizeof(ConnectionInfo) bytes), else a
// TcpError + 1 (TIMED_OUT: none within timeout_ms; 0: only what is there).
// Call the overload below.
[[nodiscard]] std::uint32_t tcp_accept(Listener listener, std::span<char> info, std::uint32_t timeout_ms);

[[nodiscard]] std::expected<ConnectionInfo, TcpError> tcp_accept(Listener listener, std::uint32_t timeout_ms);

// netstack::tcp_connect(setup, info) -> 0 once the connection is
// established (info: exactly sizeof(ConnectionInfo) bytes), else a TcpError
// + 1 (REFUSED, GAVE_UP after the timeout, ...). Waits for ARP and the
// handshake. Call the overload below.
[[nodiscard]] std::uint32_t tcp_connect(std::span<const char> setup, std::span<char> info);

[[nodiscard]] std::expected<ConnectionInfo, TcpError> tcp_connect(const ConnectSetup &setup);

// netstack::tcp_send(connection, data, info, timeout_ms) -> 0 when some of
// data was taken (info.size bytes: as much as the send buffer had room
// for), else a TcpError + 1 (TIMED_OUT: no room within timeout_ms). Taken
// data is sent as the window allows; tcp_close sends what is left. Call
// the overload below.
[[nodiscard]] std::uint32_t tcp_send(Connection connection, std::span<const std::byte> data, std::span<char> info, std::uint32_t timeout_ms);

std::expected<std::uint32_t, TcpError> tcp_send(Connection connection, std::span<const std::byte> data, std::uint32_t timeout_ms);

// netstack::tcp_receive(connection, buffer, info, timeout_ms) -> 0 with
// info.size bytes read into buffer (0: the peer closed, nothing more
// comes), else a TcpError + 1 (TIMED_OUT: nothing within timeout_ms). Call
// the overload below.
[[nodiscard]] std::uint32_t tcp_receive(Connection connection, std::span<std::byte> buffer, std::span<char> info, std::uint32_t timeout_ms);

std::expected<std::uint32_t, TcpError> tcp_receive(Connection connection, std::span<std::byte> buffer, std::uint32_t timeout_ms);

// netstack::tcp_close(connection) -> whether it was open: it closes in
// order (what was sent still goes, then a FIN) and the number is no longer
// valid; with unread data it is reset instead (RFC 2525).
// netstack::tcp_abort(connection) -> the same, but a reset at once.
bool tcp_close(Connection connection);
bool tcp_abort(Connection connection);

// netstack::tcp_settings(out) -> fills a TcpSettingsInfo (out exactly its
// size); false if out isn't. Open to programs. Call the overload below.
[[nodiscard]] bool tcp_settings(std::span<char> out);

[[nodiscard]] inline bool tcp_settings(TcpSettingsInfo &info)
{
	return netstack::tcp_settings(std::span<char>{reinterpret_cast<char *>(&info), sizeof(info)});
}

// Waiting for several at once (netsockets' wait: a program's poll): each
// sockets::WaitFor names a binding (Kind::DATAGRAM), a connection
// (STREAM) or a listener and what for (qos/modules/sockets.h).
// netstack::wait(things, timeout_ms) -> how many of things are ready (their
// ready set), 0 if timeout_ms passed first (0: only a look). The caller
// waits without using its core (woken when one of them changes; a shared
// core runs the others meanwhile). Modules only. Call the overload below.
[[nodiscard]] std::uint32_t wait(std::span<char> things, std::uint32_t timeout_ms);

[[nodiscard]] inline std::uint32_t wait(const std::span<sockets::WaitFor> things, const std::uint32_t timeout_ms)
{
	return netstack::wait(std::span<char>{reinterpret_cast<char *>(things.data()), things.size_bytes()}, timeout_ms);
}

// For a wait over several modules (netsockets::wait), modules only, between
// threads::prepare_wake and wait_for_wake:
// netstack::watch(things) -> the calling flow is woken when one of things
// changes; how many of them are ready already (nothing is written to
// things), or sockets::NOT_WATCHED. netstack::unwatch() takes it back, always.
[[nodiscard]] std::uint32_t watch(std::span<const char> things);
void unwatch();

// netstack::longest_rest(start) -> microseconds such a wait that began at
// start (uptime::milliseconds) may last before it looks again, because a
// card has no interrupt; 0: no limit
[[nodiscard]] std::uint32_t longest_rest(std::uint32_t start);

} // namespace netstack
