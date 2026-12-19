// TCP stream sockets and listeners (tcp.h). The table keeps plain numbers
// for both kinds, of its entries and of netstack's: converted here, by
// number_of and the find and take functions.
#include "tcp.h"

#include "conversions.h"
#include "streams.h"

#include "qos/modules/netsockets.h"
#include "qos/modules/netstack.h"
#include "qos/modules/programs.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>

namespace netsockets::tcp::detail {

StreamTable *streams;	// made by start()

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

std::uint32_t number_of(const Stream stream)
{
	return static_cast<std::uint32_t>(stream);
}

std::uint32_t number_of(const Listener listener)
{
	return static_cast<std::uint32_t>(listener);
}

std::uint32_t number_of(const netstack::Connection connection)
{
	return static_cast<std::uint32_t>(connection);
}

std::uint32_t number_of(const netstack::Listener listener)
{
	return static_cast<std::uint32_t>(listener);
}

// netstack's connection or listener behind the caller's stream or listener
std::optional<netstack::Connection> find(const Stream stream)
{
	const auto found = streams->find(number_of(stream), programs::current(), StreamTable::Kind::STREAM);
	return found ? std::optional{static_cast<netstack::Connection>(*found)} : std::nullopt;
}

std::optional<netstack::Listener> find(const Listener listener)
{
	const auto found = streams->find(number_of(listener), programs::current(), StreamTable::Kind::LISTENER);
	return found ? std::optional{static_cast<netstack::Listener>(*found)} : std::nullopt;
}

// The same, taken out of the table
std::optional<netstack::Connection> take(const Stream stream)
{
	const auto taken = streams->remove(number_of(stream), programs::current(), StreamTable::Kind::STREAM);
	return taken ? std::optional{static_cast<netstack::Connection>(*taken)} : std::nullopt;
}

std::optional<netstack::Listener> take(const Listener listener)
{
	const auto taken = streams->remove(number_of(listener), programs::current(), StreamTable::Kind::LISTENER);
	return taken ? std::optional{static_cast<netstack::Listener>(*taken)} : std::nullopt;
}

// A new stream of the caller's for netstack's connection; the connection
// is reset if the table is full
std::expected<StreamInfo, StreamError> add_stream(const netstack::ConnectionInfo &connection)
{
	const auto stream = streams->add(programs::current(), StreamTable::Kind::STREAM, number_of(connection.connection));
	if (!stream) {
		netstack::tcp_abort(connection.connection);
		return std::unexpected{StreamError::NO_ROOM};
	}
	return StreamInfo{.stream = static_cast<Stream>(*stream), .local = conversions::from_netstack(connection.local),
		.remote = conversions::from_netstack(connection.remote)};
}

} // namespace netsockets::tcp::detail

namespace netsockets::tcp {

void start()
{
	detail::streams = new StreamTable;
}

std::expected<Listener, StreamError> listen(const ListenSetup &setup)
{
	const auto listener = netstack::tcp_listen({.local = conversions::to_netstack(setup.local), .backlog = setup.backlog,
		.send_buffer = 0, .receive_buffer = 0});
	if (!listener) {
		return std::unexpected{detail::error_of(listener.error())};
	}
	const auto added = detail::streams->add(programs::current(), StreamTable::Kind::LISTENER, detail::number_of(*listener));
	if (!added) {
		netstack::tcp_unlisten(*listener);
		return std::unexpected{StreamError::NO_ROOM};
	}
	return static_cast<Listener>(*added);
}

std::expected<StreamInfo, StreamError> accept(const Listener listener, const std::uint32_t timeout_ms)
{
	const auto found = detail::find(listener);
	if (!found) {
		return std::unexpected{StreamError::NO_SOCKET};
	}
	const auto accepted = netstack::tcp_accept(*found, timeout_ms);
	if (!accepted) {
		return std::unexpected{detail::error_of(accepted.error())};
	}
	return detail::add_stream(*accepted);
}

std::expected<StreamInfo, StreamError> connect(const ConnectSetup &setup)
{
	const auto connected = netstack::tcp_connect({.remote = conversions::to_netstack(setup.remote),
		.local = conversions::to_netstack(setup.local), .send_buffer = 0, .receive_buffer = 0,
		.timeout_ms = setup.timeout_ms});
	if (!connected) {
		return std::unexpected{detail::error_of(connected.error())};
	}
	return detail::add_stream(*connected);
}

std::expected<std::uint32_t, StreamError> write(const Stream stream, const std::span<const std::byte> data,
	const std::uint32_t timeout_ms)
{
	const auto found = detail::find(stream);
	if (!found) {
		return std::unexpected{StreamError::NO_SOCKET};
	}
	const auto written = netstack::tcp_send(*found, data, timeout_ms);
	if (!written) {
		return std::unexpected{detail::error_of(written.error())};
	}
	return *written;
}

std::expected<std::uint32_t, StreamError> read(const Stream stream, const std::span<std::byte> buffer,
	const std::uint32_t timeout_ms)
{
	const auto found = detail::find(stream);
	if (!found) {
		return std::unexpected{StreamError::NO_SOCKET};
	}
	const auto read = netstack::tcp_receive(*found, buffer, timeout_ms);
	if (!read) {
		return std::unexpected{detail::error_of(read.error())};
	}
	return *read;
}

bool close(const Stream stream)
{
	const auto taken = detail::take(stream);
	return taken && netstack::tcp_close(*taken);
}

bool abort(const Stream stream)
{
	const auto taken = detail::take(stream);
	return taken && netstack::tcp_abort(*taken);
}

bool close(const Listener listener)
{
	const auto taken = detail::take(listener);
	return taken && netstack::tcp_unlisten(*taken);
}

void close_all(const std::uint32_t program)
{
	for (const auto &taken : detail::streams->remove_all(program)) {
		if (taken.kind == StreamTable::Kind::STREAM) {
			static_cast<void>(netstack::tcp_abort(static_cast<netstack::Connection>(taken.netstack_number)));
		} else {
			static_cast<void>(netstack::tcp_unlisten(static_cast<netstack::Listener>(taken.netstack_number)));
		}
	}
}

std::optional<netstack::Connection> connection_of(const Stream stream)
{
	return detail::find(stream);
}

std::optional<netstack::Listener> listener_of(const Listener listener)
{
	return detail::find(listener);
}

} // namespace netsockets::tcp
