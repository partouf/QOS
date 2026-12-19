// UDP sockets (datagrams.h)
#include "datagrams.h"

#include "conversions.h"
#include "sockets.h"

#include "qos/modules/netsockets.h"
#include "qos/modules/netstack.h"
#include "qos/modules/programs.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>

namespace netsockets::datagrams::detail {

SocketTable *sockets;	// made by start()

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
Socket open(const netstack::BindSetup &setup, const OpenSocket &socket)
{
	const auto binding = netstack::bind(setup);
	if (binding == netstack::Binding::NONE) {
		return Socket::NONE;
	}
	auto with_binding = socket;
	with_binding.binding = binding;
	const auto added = sockets->add(programs::current(), with_binding);
	if (!added) {
		netstack::unbind(binding);
		return Socket::NONE;
	}
	return *added;
}

SendResult send_from(const OpenSocket &socket, const Destination &destination, const std::span<const std::byte> message)
{
	return result_of(netstack::send_udp(socket.binding, {.to = conversions::to_netstack(destination.to),
		.from = conversions::to_netstack(destination.from)}, message));
}

} // namespace netsockets::datagrams::detail

namespace netsockets::datagrams {

void start()
{
	detail::sockets = new SocketTable;
}

Socket open_client(const ClientSetup &setup)
{
	return detail::open({.local = conversions::to_netstack(setup.local), .has_remote = true, .reserved = 0,
		.remote = conversions::to_netstack(setup.remote)}, {.is_client = true, .remote = setup.remote});
}

Socket open_server(const ServerSetup &setup)
{
	if (setup.local.port == 0) {
		return Socket::NONE;
	}
	return detail::open({.local = conversions::to_netstack(setup.local), .has_remote = false, .reserved = 0, .remote = {}},
		{.is_client = false, .remote = {}});
}

SendResult send(const Socket socket, const std::span<const std::byte> message)
{
	const auto found = detail::sockets->find(socket, programs::current());
	if (!found || !found->is_client) {
		return SendResult::NO_SOCKET;
	}
	return detail::send_from(*found, {.to = found->remote, .from = {}}, message);
}

SendResult send_to(const Socket socket, const Destination &destination, const std::span<const std::byte> message)
{
	const auto found = detail::sockets->find(socket, programs::current());
	if (!found || found->is_client) {
		return SendResult::NO_SOCKET;
	}
	return detail::send_from(*found, destination, message);
}

std::expected<Received, ReceiveError> receive(const Socket socket, const std::span<std::byte> buffer,
	const std::uint32_t timeout_ms)
{
	const auto found = detail::sockets->find(socket, programs::current());
	if (!found) {
		return std::unexpected{ReceiveError::NO_SOCKET};
	}
	netstack::ReceivedInfo info{};
	const auto result = netstack::receive_udp(found->binding, buffer, info, timeout_ms);
	if (result == netstack::ReceiveResult::TIMED_OUT) {
		return std::unexpected{ReceiveError::TIMED_OUT};
	}
	if (result != netstack::ReceiveResult::RECEIVED) {
		return std::unexpected{ReceiveError::NO_SOCKET};	// closed meanwhile
	}
	return Received{.size = info.size, .source = conversions::from_netstack(info.source),
		.local = conversions::from_netstack(info.local), .truncated = info.truncated, .reserved = 0};
}

bool close(const Socket socket)
{
	const auto binding = detail::sockets->remove(socket, programs::current());
	if (!binding) {
		return false;
	}
	netstack::unbind(*binding);
	return true;
}

void close_all(const std::uint32_t program)
{
	for (const auto binding : detail::sockets->remove_all(program)) {
		netstack::unbind(binding);
	}
}

std::optional<netstack::Binding> binding_of(const Socket socket)
{
	const auto found = detail::sockets->find(socket, programs::current());
	return found ? std::optional{found->binding} : std::nullopt;
}

} // namespace netsockets::datagrams
