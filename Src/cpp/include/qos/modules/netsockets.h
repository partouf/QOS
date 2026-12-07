#pragma once

// The interface of the module netsockets (Src/modules/netsockets/): UDP
// sockets over the module netstack, each bound to one local address of
// this host or to any (0.0.0.0: every address of every interface) and a
// port. A client socket talks to one remote endpoint: it sends there (from
// the interface the route takes) and only receives from there. A server
// socket listens on its port: it receives from anyone and answers with
// send_to. Plain C++: it needs nothing from QOS.
// Open to programs: a program's sockets are its own, and are closed when
// it ends.
//
//   const auto socket = netsockets::open_client({.remote = {.address = {10, 0, 2, 2}, .port = 5555}});
//   netsockets::send(socket, message);		// std::span<const std::byte>
//   const auto reply = netsockets::receive(socket, buffer, 1000);	// up to a second
//   if (reply) { ... reply->size bytes from reply->source ... }
//   netsockets::close(socket);

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>

namespace netsockets {

enum class Socket : std::uint32_t {
	NONE = 0xFFFFFFFF,
};

struct Address {
	std::uint8_t octets[4];
};

struct Endpoint {
	Address address;
	std::uint16_t port;
};
static_assert(sizeof(Endpoint) == 6);

struct ClientSetup {
	Endpoint remote;	// where messages go, and the only sender received from
	Endpoint local;		// where they come from: address 0.0.0.0 any, port 0 a free one (49152 and up)
};
static_assert(sizeof(ClientSetup) == 12);

struct ServerSetup {
	Endpoint local;		// where it listens: address 0.0.0.0 every address; the port isn't 0
};
static_assert(sizeof(ServerSetup) == 6);

enum class SendResult : std::uint32_t {
	SENT,
	NO_INTERFACE,		// no interface has the socket's address, or there is none (etc/network.conf)
	NO_ROUTE,
	NO_NEIGHBOUR,		// the next hop didn't answer ARP in time
	TOO_BIG,		// more than MAX_MESSAGE
	DEVICE_REFUSED,
	NO_SOCKET,		// not an open socket of the caller's (or send on a server socket: send_to)
};

// A received message: size bytes of it in the buffer, from source, sent to
// local (one of this host's addresses, or a broadcast address)
struct Received {
	std::uint32_t size;
	Endpoint source;
	Address local;		// a server on every address answers from here (send_to's from)
	bool truncated;		// it was bigger than the buffer: the rest is lost
	std::uint8_t reserved;
};
static_assert(sizeof(Received) == 16);

enum class ReceiveError : std::uint32_t {
	TIMED_OUT,
	NO_SOCKET,
};

constexpr std::uint32_t MAX_MESSAGE = 1500 - 20 - 8;

// netsockets::open_client(setup) -> a new client socket as a number
// (Socket::NONE: none: the local address isn't this host's, the local port
// taken, no free socket). Call the overload below.
std::uint32_t open_client(std::span<const char> setup);

inline Socket open_client(const ClientSetup &setup)
{
	return static_cast<Socket>(netsockets::open_client(
		std::span<const char>{reinterpret_cast<const char *>(&setup), sizeof(setup)}));
}

// netsockets::open_server(setup) -> a new server socket as a number
// (Socket::NONE as above, or port 0). Call the overload below.
std::uint32_t open_server(std::span<const char> setup);

inline Socket open_server(const ServerSetup &setup)
{
	return static_cast<Socket>(netsockets::open_server(
		std::span<const char>{reinterpret_cast<const char *>(&setup), sizeof(setup)}));
}

// netsockets::send(socket, message) -> a SendResult as a number: the
// message as one datagram to a client socket's remote endpoint. Call the
// overload below.
std::uint32_t send(std::uint32_t socket, std::span<const char> message);

inline SendResult send(const Socket socket, const std::span<const std::byte> message)
{
	return static_cast<SendResult>(netsockets::send(static_cast<std::uint32_t>(socket),
		std::span<const char>{reinterpret_cast<const char *>(message.data()), message.size()}));
}

// Where send_to sends: to an endpoint, from one of this host's addresses
// (0.0.0.0: the socket's, or for a socket on every address the one the
// route takes; answering, Received::local)
struct Destination {
	Endpoint to;
	Address from;
};
static_assert(sizeof(Destination) == 10);

// netsockets::send_to(socket, destination, message) -> a SendResult as a
// number: the message as one datagram from a server socket to destination
// (exactly sizeof(Destination) bytes; NO_SOCKET also for a from address
// that isn't the socket's or this host's). Call the overload below.
std::uint32_t send_to(std::uint32_t socket, std::span<const char> destination, std::span<const char> message);

inline SendResult send_to(const Socket socket, const Destination &destination, const std::span<const std::byte> message)
{
	return static_cast<SendResult>(netsockets::send_to(static_cast<std::uint32_t>(socket),
		std::span<const char>{reinterpret_cast<const char *>(&destination), sizeof(destination)},
		std::span<const char>{reinterpret_cast<const char *>(message.data()), message.size()}));
}

// netsockets::receive(socket, buffer, received, timeout_ms) -> 0 if a
// message was copied into buffer (received: exactly sizeof(Received) bytes
// says how much and from where), else a ReceiveError + 1. Waits up to
// timeout_ms (0: only what is there). Call the overload below.
std::uint32_t receive(std::uint32_t socket, std::span<char> buffer, std::span<char> received, std::uint32_t timeout_ms);

inline std::expected<Received, ReceiveError> receive(const Socket socket, const std::span<std::byte> buffer,
	const std::uint32_t timeout_ms)
{
	Received received{};
	const auto result = netsockets::receive(static_cast<std::uint32_t>(socket),
		std::span<char>{reinterpret_cast<char *>(buffer.data()), buffer.size()},
		std::span<char>{reinterpret_cast<char *>(&received), sizeof(received)}, timeout_ms);
	if (result != 0) {
		return std::unexpected(static_cast<ReceiveError>(result - 1));
	}
	return received;
}

// netsockets::close(socket) -> whether it was an open socket of the
// caller's (now closed; what it had received is dropped). Call the
// overload below.
bool close(std::uint32_t socket);

inline bool close(const Socket socket)
{
	return netsockets::close(static_cast<std::uint32_t>(socket));
}

} // namespace netsockets
