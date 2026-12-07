#pragma once

// The interface of the module netsockets (Src/modules/netsockets/): UDP
// sockets over the module netstack, on one network device (a driver
// module's name and the device's number, as the module netdev knows them).
// A client socket talks to one remote endpoint: it sends there and only
// receives from there. A server socket listens on a port: it receives from
// anyone and answers with send_to. Plain C++: it needs nothing from QOS.
// Open to programs: a program's sockets are its own, and are closed when
// it ends.
//
//   const auto socket = netsockets::open_client("e1000", {.device = 0,
//       .remote = {.address = {10, 0, 2, 2}, .port = 5555}});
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
	std::uint32_t device;		// the driver's device number
	Endpoint remote;		// where messages go, and the only sender received from
	std::uint16_t local_port;	// where they come from; 0: a free one (49152 and up)
};
static_assert(sizeof(ClientSetup) == 12);

struct ServerSetup {
	std::uint32_t device;
	std::uint16_t local_port;	// where it listens
	std::uint16_t reserved;
};
static_assert(sizeof(ServerSetup) == 8);

enum class SendResult : std::uint32_t {
	SENT,
	NO_INTERFACE,		// the device isn't configured (etc/network.conf)
	NO_ROUTE,
	NO_NEIGHBOUR,		// the next hop didn't answer ARP in time
	TOO_BIG,		// more than MAX_MESSAGE
	DEVICE_REFUSED,
	NO_SOCKET,		// not an open socket of the caller's (or send on a server socket: send_to)
};

// A received message: size bytes of it in the buffer, from source
struct Received {
	std::uint32_t size;
	Endpoint source;
	bool truncated;		// it was bigger than the buffer: the rest is lost
	std::uint8_t reserved;
};
static_assert(sizeof(Received) == 12);

enum class ReceiveError : std::uint32_t {
	TIMED_OUT,
	NO_SOCKET,
};

constexpr std::uint32_t MAX_MESSAGE = 1500 - 20 - 8;

// netsockets::open_client(driver, setup) -> a new client socket as a
// number (Socket::NONE: none: no such device or not configured, the local
// port taken, no free socket). Call the overload below.
std::uint32_t open_client(std::string_view driver, std::span<const char> setup);

inline Socket open_client(const std::string_view driver, const ClientSetup &setup)
{
	return static_cast<Socket>(netsockets::open_client(driver,
		std::span<const char>{reinterpret_cast<const char *>(&setup), sizeof(setup)}));
}

// netsockets::open_server(driver, setup) -> a new server socket as a number
// (Socket::NONE as above). Call the overload below.
std::uint32_t open_server(std::string_view driver, std::span<const char> setup);

inline Socket open_server(const std::string_view driver, const ServerSetup &setup)
{
	return static_cast<Socket>(netsockets::open_server(driver,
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

// netsockets::send_to(socket, destination, message) -> a SendResult as a
// number: the message as one datagram from a server socket to destination
// (exactly sizeof(Endpoint) bytes; a sender it received from, say). Call
// the overload below.
std::uint32_t send_to(std::uint32_t socket, std::span<const char> destination, std::span<const char> message);

inline SendResult send_to(const Socket socket, const Endpoint &destination, const std::span<const std::byte> message)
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
