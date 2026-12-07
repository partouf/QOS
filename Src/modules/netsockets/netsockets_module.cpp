// The ring 0 module netsockets: UDP sockets over the module netstack
// (interface: qos/modules/netsockets.h). This file is the exports; the
// table of sockets is sockets.h. A socket is a netstack binding (a local
// address or any, and a port; a client's also names its remote endpoint,
// so it only receives from there) owned by the program that opened it
// (programs::current(); programs::NONE for a module): only it can use or
// close it. The module subscribes to programs::TOPIC and closes an ended
// program's sockets at the start of its next call, as channels does with
// its connections.
#include "sockets.h"
#include "qos/modules/events.h"
#include "qos/modules/netsockets.h"
#include "qos/modules/netstack.h"
#include "qos/modules/programs.h"
#include "qos/abi/module_api.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>

namespace netsockets::detail {

// Made by init() (no global constructors in a module)
SocketTable *sockets;
std::uint32_t mailbox;	// programs::TOPIC

void close_ended()
{
	events::Event event{};
	while (events::receive(mailbox, event)) {
		if (event.kind != programs::ENDED) {
			continue;
		}
		for (const auto binding : sockets->remove_all(event.key)) {
			netstack::unbind(binding);
		}
	}
}

netstack::Endpoint endpoint_of(const Endpoint &endpoint)
{
	return netstack::Endpoint{.address = {{endpoint.address.octets[0], endpoint.address.octets[1],
		endpoint.address.octets[2], endpoint.address.octets[3]}}, .port = endpoint.port};
}

Endpoint endpoint_of(const netstack::Endpoint &endpoint)
{
	return Endpoint{.address = {{endpoint.address.octets[0], endpoint.address.octets[1], endpoint.address.octets[2],
		endpoint.address.octets[3]}}, .port = endpoint.port};
}

SendResult result_of(const netstack::SendResult result)
{
	switch (result) {
	case netstack::SendResult::SENT:
		return SendResult::SENT;
	case netstack::SendResult::NO_INTERFACE:
		return SendResult::NO_INTERFACE;
	case netstack::SendResult::NO_ROUTE:
		return SendResult::NO_ROUTE;
	case netstack::SendResult::NO_NEIGHBOUR:
		return SendResult::NO_NEIGHBOUR;
	case netstack::SendResult::TOO_BIG:
		return SendResult::TOO_BIG;
	case netstack::SendResult::DEVICE_REFUSED:
		return SendResult::DEVICE_REFUSED;
	case netstack::SendResult::BAD_ARGUMENTS:
		break;
	}
	return SendResult::NO_SOCKET;
}

// Bind and add the socket; Socket::NONE if either fails
std::uint32_t open(const netstack::BindSetup &setup, const OpenSocket &socket)
{
	const auto binding = netstack::bind(setup);
	if (binding == netstack::Binding::NONE) {
		return static_cast<std::uint32_t>(Socket::NONE);
	}
	auto with_binding = socket;
	with_binding.binding = binding;
	const auto added = sockets->add(programs::current(), with_binding);
	if (!added) {
		netstack::unbind(binding);
		return static_cast<std::uint32_t>(Socket::NONE);
	}
	return static_cast<std::uint32_t>(*added);
}

netstack::Address address_of(const Address &address)
{
	return netstack::Address{{address.octets[0], address.octets[1], address.octets[2], address.octets[3]}};
}

SendResult send_from(const OpenSocket &socket, const Destination &destination, const std::span<const char> message)
{
	return result_of(netstack::send_udp(socket.binding, {.to = endpoint_of(destination.to),
		.from = address_of(destination.from)}, std::as_bytes(message)));
}

std::uint32_t init(const qos::module_api::Environment &)
{
	sockets = new SocketTable;
	mailbox = events::new_mailbox();
	return mailbox == events::NONE || events::subscribe(mailbox, events::find_topic(programs::TOPIC), events::ANY) == events::NONE
		? 1 : 0;
}

} // namespace netsockets::detail

std::uint32_t netsockets::open_client(const std::span<const char> setup)
{
	detail::close_ended();
	ClientSetup given;
	if (setup.size() != sizeof(given)) {
		return static_cast<std::uint32_t>(Socket::NONE);
	}
	memcpy(&given, setup.data(), sizeof(given));
	return detail::open({.local = detail::endpoint_of(given.local), .has_remote = true, .reserved = 0,
		.remote = detail::endpoint_of(given.remote)}, {.is_client = true, .remote = given.remote});
}

std::uint32_t netsockets::open_server(const std::span<const char> setup)
{
	detail::close_ended();
	ServerSetup given;
	if (setup.size() != sizeof(given)) {
		return static_cast<std::uint32_t>(Socket::NONE);
	}
	memcpy(&given, setup.data(), sizeof(given));
	if (given.local.port == 0) {
		return static_cast<std::uint32_t>(Socket::NONE);	// a server listens on a known port
	}
	return detail::open({.local = detail::endpoint_of(given.local), .has_remote = false, .reserved = 0, .remote = {}},
		{.is_client = false, .remote = {}});
}

std::uint32_t netsockets::send(const std::uint32_t socket, const std::span<const char> message)
{
	detail::close_ended();
	const auto found = detail::sockets->find(static_cast<Socket>(socket), programs::current());
	if (!found || !found->is_client) {
		return static_cast<std::uint32_t>(SendResult::NO_SOCKET);
	}
	return static_cast<std::uint32_t>(detail::send_from(*found, {.to = found->remote, .from = {}}, message));
}

std::uint32_t netsockets::send_to(const std::uint32_t socket, const std::span<const char> destination,
	const std::span<const char> message)
{
	detail::close_ended();
	const auto found = detail::sockets->find(static_cast<Socket>(socket), programs::current());
	Destination given;
	if (!found || found->is_client || destination.size() != sizeof(given)) {
		return static_cast<std::uint32_t>(SendResult::NO_SOCKET);
	}
	memcpy(&given, destination.data(), sizeof(given));
	return static_cast<std::uint32_t>(detail::send_from(*found, given, message));
}

std::uint32_t netsockets::receive(const std::uint32_t socket, const std::span<char> buffer, const std::span<char> received,
	const std::uint32_t timeout_ms)
{
	constexpr auto NO_SOCKET = static_cast<std::uint32_t>(ReceiveError::NO_SOCKET) + 1;
	constexpr auto TIMED_OUT = static_cast<std::uint32_t>(ReceiveError::TIMED_OUT) + 1;
	detail::close_ended();
	const auto found = detail::sockets->find(static_cast<Socket>(socket), programs::current());
	if (!found || received.size() != sizeof(Received)) {
		return NO_SOCKET;
	}
	netstack::ReceivedInfo info{};
	const auto result = netstack::receive_udp(found->binding, std::as_writable_bytes(buffer), info, timeout_ms);
	if (result == netstack::ReceiveResult::TIMED_OUT) {
		return TIMED_OUT;
	}
	if (result != netstack::ReceiveResult::RECEIVED) {
		return NO_SOCKET;	// closed meanwhile
	}
	const Received out{.size = info.size, .source = detail::endpoint_of(info.source),
		.local = {{info.local.octets[0], info.local.octets[1], info.local.octets[2], info.local.octets[3]}},
		.truncated = info.truncated, .reserved = 0};
	memcpy(received.data(), &out, sizeof(out));
	return 0;
}

bool netsockets::close(const std::uint32_t socket)
{
	detail::close_ended();
	const auto binding = detail::sockets->remove(static_cast<Socket>(socket), programs::current());
	if (!binding) {
		return false;
	}
	netstack::unbind(*binding);
	return true;
}

namespace netsockets::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::span<const char>)>(netsockets::open_client)>(
		"open_client"),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::span<const char>)>(netsockets::open_server)>(
		"open_server"),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::uint32_t, std::span<const char>)>(
		netsockets::send)>("send"),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::uint32_t, std::span<const char>, std::span<const char>)>(
		netsockets::send_to)>("send_to"),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::uint32_t, std::span<char>, std::span<char>, std::uint32_t)>(
		netsockets::receive)>("receive"),
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t)>(netsockets::close)>("close"),
};

} // namespace netsockets::detail

QOS_MODULE("netsockets", netsockets::detail::EXPORTS, netsockets::detail::init);
