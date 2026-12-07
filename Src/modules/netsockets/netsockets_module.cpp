// The ring 0 module netsockets: UDP sockets and TCP stream sockets over
// the module netstack (interface: qos/modules/netsockets.h). This file is
// the exports; the table of datagram sockets is sockets.h, that of streams
// and listeners streams.h. A socket is a netstack binding (a local
// address or any, and a port; a client's also names its remote endpoint,
// so it only receives from there) owned by the program that opened it
// (programs::current(); programs::NONE for a module): only it can use or
// close it. The module subscribes to programs::TOPIC and closes an ended
// program's sockets at the start of its next call, as channels does with
// its connections (netstack resets an ended program's streams itself too,
// in its next step).
#include "sockets.h"
#include "streams.h"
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
StreamTable *streams;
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
		for (const auto &taken : streams->remove_all(event.key)) {
			if (taken.kind == StreamTable::Kind::STREAM) {
				netstack::tcp_abort(taken.netstack_number);
			} else {
				netstack::tcp_unlisten(taken.netstack_number);
			}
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

StreamError error_of(const netstack::TcpError error)
{
	switch (error) {
	case netstack::TcpError::TIMED_OUT:
		return StreamError::TIMED_OUT;
	case netstack::TcpError::NO_CONNECTION:
		return StreamError::NO_SOCKET;
	case netstack::TcpError::RESET:
		return StreamError::RESET;
	case netstack::TcpError::REFUSED:
		return StreamError::REFUSED;
	case netstack::TcpError::GAVE_UP:
		return StreamError::GAVE_UP;
	case netstack::TcpError::ABORTED:
		return StreamError::ABORTED;
	case netstack::TcpError::NO_INTERFACE:
		return StreamError::NO_INTERFACE;
	case netstack::TcpError::NO_ROUTE:
		return StreamError::NO_ROUTE;
	case netstack::TcpError::NO_NEIGHBOUR:
		return StreamError::NO_NEIGHBOUR;
	case netstack::TcpError::ADDRESS_IN_USE:
		return StreamError::ADDRESS_IN_USE;
	case netstack::TcpError::NO_ROOM:
		return StreamError::NO_ROOM;
	case netstack::TcpError::BAD_ARGUMENTS:
		break;
	}
	return StreamError::BAD_ARGUMENTS;
}

std::uint32_t failure(const StreamError error)
{
	return static_cast<std::uint32_t>(error) + 1;
}

// A new stream of the caller's for netstack's connection, its info filled
// in; the connection is reset if the table is full
std::uint32_t add_stream(const netstack::ConnectionInfo &connection, const std::span<char> info)
{
	const auto number = static_cast<std::uint32_t>(connection.connection);
	const auto stream = streams->add(programs::current(), StreamTable::Kind::STREAM, number);
	if (!stream) {
		netstack::tcp_abort(number);
		return failure(StreamError::NO_ROOM);
	}
	const StreamInfo out{.stream = static_cast<Stream>(*stream), .local = endpoint_of(connection.local),
		.remote = endpoint_of(connection.remote)};
	memcpy(info.data(), &out, sizeof(out));
	return 0;
}

std::uint32_t init(const qos::module_api::Environment &)
{
	sockets = new SocketTable;
	streams = new StreamTable;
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

std::uint32_t netsockets::listen(const std::span<const char> setup)
{
	detail::close_ended();
	ListenSetup given;
	if (setup.size() != sizeof(given)) {
		return static_cast<std::uint32_t>(Listener::NONE);
	}
	memcpy(&given, setup.data(), sizeof(given));
	const auto listener = netstack::tcp_listen({.local = detail::endpoint_of(given.local), .backlog = given.backlog,
		.send_buffer = 0, .receive_buffer = 0});
	if (listener == netstack::Listener::NONE) {
		return static_cast<std::uint32_t>(Listener::NONE);
	}
	const auto added = detail::streams->add(programs::current(), StreamTable::Kind::LISTENER,
		static_cast<std::uint32_t>(listener));
	if (!added) {
		netstack::tcp_unlisten(listener);
		return static_cast<std::uint32_t>(Listener::NONE);
	}
	return *added;
}

std::uint32_t netsockets::accept(const std::uint32_t listener, const std::span<char> info, const std::uint32_t timeout_ms)
{
	detail::close_ended();
	const auto found = detail::streams->find(listener, programs::current(), StreamTable::Kind::LISTENER);
	if (!found || info.size() != sizeof(StreamInfo)) {
		return detail::failure(StreamError::NO_SOCKET);
	}
	const auto accepted = netstack::tcp_accept(static_cast<netstack::Listener>(*found), timeout_ms);
	if (!accepted) {
		return detail::failure(detail::error_of(accepted.error()));
	}
	return detail::add_stream(*accepted, info);
}

std::uint32_t netsockets::connect(const std::span<const char> setup, const std::span<char> info)
{
	detail::close_ended();
	ConnectSetup given;
	if (setup.size() != sizeof(given) || info.size() != sizeof(StreamInfo)) {
		return detail::failure(StreamError::BAD_ARGUMENTS);
	}
	memcpy(&given, setup.data(), sizeof(given));
	const auto connected = netstack::tcp_connect({.remote = detail::endpoint_of(given.remote),
		.local = detail::endpoint_of(given.local), .send_buffer = 0, .receive_buffer = 0, .timeout_ms = given.timeout_ms});
	if (!connected) {
		return detail::failure(detail::error_of(connected.error()));
	}
	return detail::add_stream(*connected, info);
}

std::uint32_t netsockets::write(const std::uint32_t stream, const std::span<const char> data, const std::span<char> info,
	const std::uint32_t timeout_ms)
{
	detail::close_ended();
	const auto found = detail::streams->find(stream, programs::current(), StreamTable::Kind::STREAM);
	if (!found || info.size() != sizeof(TransferInfo)) {
		return detail::failure(StreamError::NO_SOCKET);
	}
	const auto written = netstack::tcp_send(static_cast<netstack::Connection>(*found), std::as_bytes(data), timeout_ms);
	if (!written) {
		return detail::failure(detail::error_of(written.error()));
	}
	const TransferInfo out{.size = *written};
	memcpy(info.data(), &out, sizeof(out));
	return 0;
}

std::uint32_t netsockets::read(const std::uint32_t stream, const std::span<char> buffer, const std::span<char> info,
	const std::uint32_t timeout_ms)
{
	detail::close_ended();
	const auto found = detail::streams->find(stream, programs::current(), StreamTable::Kind::STREAM);
	if (!found || info.size() != sizeof(TransferInfo)) {
		return detail::failure(StreamError::NO_SOCKET);
	}
	const auto read = netstack::tcp_receive(static_cast<netstack::Connection>(*found), std::as_writable_bytes(buffer),
		timeout_ms);
	if (!read) {
		return detail::failure(detail::error_of(read.error()));
	}
	const TransferInfo out{.size = *read};
	memcpy(info.data(), &out, sizeof(out));
	return 0;
}

bool netsockets::close_stream(const std::uint32_t stream)
{
	detail::close_ended();
	const auto taken = detail::streams->remove(stream, programs::current(), StreamTable::Kind::STREAM);
	return taken && netstack::tcp_close(*taken);
}

bool netsockets::abort_stream(const std::uint32_t stream)
{
	detail::close_ended();
	const auto taken = detail::streams->remove(stream, programs::current(), StreamTable::Kind::STREAM);
	return taken && netstack::tcp_abort(*taken);
}

bool netsockets::close_listener(const std::uint32_t listener)
{
	detail::close_ended();
	const auto taken = detail::streams->remove(listener, programs::current(), StreamTable::Kind::LISTENER);
	return taken && netstack::tcp_unlisten(*taken);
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
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::span<const char>)>(netsockets::listen)>("listen"),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::uint32_t, std::span<char>, std::uint32_t)>(
		netsockets::accept)>("accept"),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::span<const char>, std::span<char>)>(
		netsockets::connect)>("connect"),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::uint32_t, std::span<const char>, std::span<char>,
		std::uint32_t)>(netsockets::write)>("write"),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::uint32_t, std::span<char>, std::span<char>,
		std::uint32_t)>(netsockets::read)>("read"),
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t)>(netsockets::close_stream)>("close_stream"),
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t)>(netsockets::abort_stream)>("abort_stream"),
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t)>(netsockets::close_listener)>("close_listener"),
};

} // namespace netsockets::detail

QOS_MODULE("netsockets", netsockets::detail::EXPORTS, netsockets::detail::init);
