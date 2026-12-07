// udpsend [--reply] HOST PORT MESSAGE...: sends the message (the
// arguments after PORT, separated by spaces) as one UDP datagram through a
// client socket of the module netsockets (from any address: the interface
// the route takes) to HOST (a.b.c.d or a name from etc/hosts, through
// getaddrinfo) port PORT (a number or a service name), and says how it went;
// with --reply it then waits up to two seconds for an answer from there
// and prints it. Exits with 0 when it was sent (and answered), 1 for bad
// arguments, 2 if no socket could be opened, 3 if sending failed, 4
// without an answer.
//
//   udpsend --reply host 5555 hello from QOS
#include <netdb.h>
#include <netinet/in.h>

#include "qos/modules/netsockets.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <string>
#include <string_view>

using namespace std::literals;

namespace udpsend::detail {

struct Destination {
	netsockets::Address address;
	std::uint16_t port;
};

// HOST and PORT through getaddrinfo, or why not (gai_strerror)
std::expected<Destination, std::string_view> destination_of(const std::string_view host, const std::string_view port)
{
	addrinfo hints{};
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_DGRAM;
	addrinfo *found = nullptr;
	if (const int error = getaddrinfo(std::string{host}.c_str(), std::string{port}.c_str(), &hints, &found); error != 0) {
		return std::unexpected(std::string_view{gai_strerror(error)});
	}
	const auto *const ipv4 = reinterpret_cast<const sockaddr_in *>(found->ai_addr);
	Destination destination{};
	std::memcpy(&destination.address.octets, &ipv4->sin_addr.s_addr, sizeof(destination.address.octets));
	destination.port = ntohs(ipv4->sin_port);
	freeaddrinfo(found);
	return destination;
}

std::string_view name_of(const netsockets::SendResult result)
{
	switch (result) {
	case netsockets::SendResult::SENT:
		return "sent"sv;
	case netsockets::SendResult::NO_INTERFACE:
		return "no interface (etc/network.conf)"sv;
	case netsockets::SendResult::NO_ROUTE:
		return "no route to the address"sv;
	case netsockets::SendResult::NO_NEIGHBOUR:
		return "the next hop didn't answer ARP"sv;
	case netsockets::SendResult::TOO_BIG:
		return "the message is too big"sv;
	case netsockets::SendResult::DEVICE_REFUSED:
		return "the device refused the frame"sv;
	case netsockets::SendResult::NO_SOCKET:
		return "no such socket"sv;
	}
	return "unknown result"sv;
}

} // namespace udpsend::detail

int main()
{
	namespace detail = udpsend::detail;
	constexpr std::uint32_t REPLY_TIMEOUT = 2000;	// milliseconds
	const auto arguments = qos::runtime::arguments();
	const bool waits_for_reply = !arguments.empty() && arguments[0] == "--reply"sv;
	const std::uint32_t first = waits_for_reply ? 1 : 0;	// HOST
	auto &err = qos::runtime::stream::err();
	if (arguments.size() < first + 3) {
		qos::runtime::println(err, "usage: udpsend [--reply] HOST PORT MESSAGE...");
		return 1;
	}
	const auto destination = detail::destination_of(arguments[first], arguments[first + 1]);
	if (!destination) {
		qos::runtime::println(err, "udpsend: {} {}: {}", arguments[first], arguments[first + 1], destination.error());
		return 1;
	}
	const auto &address = destination->address;
	const auto port = destination->port;
	std::string message;
	for (std::uint32_t i = first + 2; i < arguments.size(); ++i) {
		message += i == first + 2 ? ""sv : " "sv;
		message += arguments[i];
	}
	const auto socket = netsockets::open_client({.remote = {.address = address, .port = port}, .local = {}});
	if (socket == netsockets::Socket::NONE) {
		qos::runtime::println(err, "udpsend: no socket");
		return 2;
	}
	const auto result = netsockets::send(socket, std::as_bytes(std::span{message}));
	qos::runtime::println("udpsend: {} bytes to {}.{}.{}.{}:{}: {}", message.size(), address.octets[0],
		address.octets[1], address.octets[2], address.octets[3], port, detail::name_of(result));
	if (result != netsockets::SendResult::SENT || !waits_for_reply) {
		netsockets::close(socket);
		return result == netsockets::SendResult::SENT ? 0 : 3;
	}
	char reply[netsockets::MAX_MESSAGE];
	const auto received = netsockets::receive(socket, std::as_writable_bytes(std::span{reply}), REPLY_TIMEOUT);
	netsockets::close(socket);
	if (!received) {
		qos::runtime::println("udpsend: no reply ({})",
			received.error() == netsockets::ReceiveError::TIMED_OUT ? "timed out"sv : "no socket"sv);
		return 4;
	}
	qos::runtime::println("udpsend: reply of {} bytes: {}", received->size, std::string_view{reply, received->size});
	return 0;
}
