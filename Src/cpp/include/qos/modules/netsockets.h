#pragma once

// The interface of the module netsockets (Src/modules/netsockets/): sockets
// over the module netstack. For now client sockets for UDP: one network
// device (a driver module's name and the device's number, as the module
// netdev knows them) and one remote endpoint; messages sent on it go out
// as UDP datagrams from its local port. Plain C++: it needs nothing from
// QOS. Open to programs: a program's sockets are its own, and are closed
// when it ends.
//
//   const auto socket = netsockets::open_client("e1000", {.device = 0,
//       .remote = {.address = {10, 0, 2, 2}, .port = 5555}});
//   if (socket != netsockets::Socket::NONE) {
//       netsockets::send(socket, message);	// std::span<const std::byte>
//       netsockets::close(socket);
//   }

#include <cstddef>
#include <cstdint>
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

struct ClientSetup {
	std::uint32_t device;		// the driver's device number
	Endpoint remote;		// where messages go
	std::uint16_t local_port;	// where they come from; 0: a free one (49152 and up)
};
static_assert(sizeof(ClientSetup) == 12);

// What sending did (netstack's result)
enum class SendResult : std::uint32_t {
	SENT,
	NO_INTERFACE,		// the device isn't configured (netstack::configure)
	NO_ROUTE,
	NO_NEIGHBOUR,		// the next hop didn't answer ARP in time
	TOO_BIG,		// more than MAX_MESSAGE
	DEVICE_REFUSED,
	NO_SOCKET,		// not an open socket of the caller's
};

constexpr std::uint32_t MAX_MESSAGE = 1500 - 20 - 8;

// netsockets::open_client(driver, setup) -> a new client socket as a
// number (Socket::NONE: none: the driver name too long, the local port
// taken, no free socket). Call the overload below.
std::uint32_t open_client(std::string_view driver, std::span<const char> setup);

inline Socket open_client(const std::string_view driver, const ClientSetup &setup)
{
	return static_cast<Socket>(netsockets::open_client(driver,
		std::span<const char>{reinterpret_cast<const char *>(&setup), sizeof(setup)}));
}

// netsockets::send(socket, message) -> a SendResult as a number: the
// message as one datagram to the socket's remote endpoint. Call the
// overload below.
std::uint32_t send(std::uint32_t socket, std::span<const char> message);

inline SendResult send(const Socket socket, const std::span<const std::byte> message)
{
	return static_cast<SendResult>(netsockets::send(static_cast<std::uint32_t>(socket),
		std::span<const char>{reinterpret_cast<const char *>(message.data()), message.size()}));
}

// netsockets::close(socket) -> whether it was an open socket of the
// caller's (now closed). Call the overload below.
bool close(std::uint32_t socket);

inline bool close(const Socket socket)
{
	return netsockets::close(static_cast<std::uint32_t>(socket));
}

} // namespace netsockets
