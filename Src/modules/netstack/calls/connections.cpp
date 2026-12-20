// TCP for netstack's callers (connections.h)
#include "calls/connections.h"

#include "calls/conversions.h"
#include "link/link.h"
#include "polling.h"
#include "ip/routing.h"
#include "stack.h"
#include "tcp/tcp_settings.h"
#include "calls/waiters.h"

#include "qos/modules/netstack.h"
#include "qos/modules/programs.h"
#include "qos/modules/uptime.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>

namespace netstack::connections {

std::expected<Listener, TcpError> listen(const ListenSetup &setup)
{
	const auto local = conversions::to_tcp(setup.local);
	const auto address = local.address == ipv4::ANY ? std::nullopt : std::optional{local.address};
	if (address && stack::interfaces().owner_of(*address) == nullptr) {
		return std::unexpected{TcpError::NO_INTERFACE};	// not an address of this host
	}
	return stack::tcp().listen({.address = address, .port = local.port, .backlog = setup.backlog,
		.send_buffer = setup.send_buffer, .receive_buffer = setup.receive_buffer, .owner = programs::current()});
}

bool unlisten(const Listener listener)
{
	const bool was_listening = stack::tcp().unlisten(listener, uptime::milliseconds());
	stack::step();
	return was_listening;
}

std::expected<ConnectionInfo, TcpError> accept(const Listener listener, const std::uint32_t timeout_ms)
{
	const auto start = uptime::milliseconds();
	for (;;) {
		stack::step();
		const auto accepted = stack::tcp().accept(listener);
		if (!accepted) {
			return std::unexpected{accepted.error()};
		}
		if (*accepted) {
			return **accepted;
		}
		const waiters::Object objects[] = {waiters::of(listener)};
		if (!waiters::wait(objects, start, timeout_ms, [&] { return stack::tcp().can_accept(listener); })) {
			return std::unexpected{TcpError::TIMED_OUT};
		}
	}
}

std::expected<ConnectionInfo, TcpError> connect(const ConnectSetup &setup)
{
	const auto remote = conversions::to_tcp(setup.remote);
	const auto local = conversions::to_tcp(setup.local);
	if (remote.port == tcp::Port{0} || remote.address == ipv4::ANY || stack::is_broadcast(remote.address)) {
		return std::unexpected{TcpError::BAD_ARGUMENTS};
	}
	const auto bound = local.address == ipv4::ANY ? std::nullopt : std::optional{local.address};
	const auto route = routing::route(stack::interfaces(), remote.address, bound);
	if (!route) {
		return std::unexpected{route.error() == SendResult::NO_ROUTE ? TcpError::NO_ROUTE : TcpError::NO_INTERFACE};
	}
	// the next hop's MAC now, outside every lock: TCP never waits for ARP later
	const auto mac = link::resolve(*route->interface, route->next_hop);
	if (!mac) {
		return std::unexpected{TcpError::NO_NEIGHBOUR};
	}
	const auto opened = stack::tcp().connect({.path = {.interface = route->interface, .source = route->source,
		.next_hop = route->next_hop, .mac = *mac}, .remote = remote, .local_port = local.port,
		.send_buffer = setup.send_buffer, .receive_buffer = setup.receive_buffer, .timeout = setup.timeout_ms,
		.owner = programs::current()}, uptime::milliseconds());
	if (!opened) {
		return std::unexpected{opened.error()};
	}
	const auto connection = opened->connection;
	const auto start = uptime::milliseconds();
	for (;;) {
		stack::step();
		const auto status = stack::tcp().status(connection);
		if (!status) {
			return std::unexpected{TcpError::NO_CONNECTION};
		}
		if (status->state == tcp::State::CLOSED) {
			stack::tcp().close(connection, uptime::milliseconds());	// lets the slot go
			return std::unexpected{status->error};
		}
		if (status->state != tcp::State::SYN_SENT && status->state != tcp::State::SYN_RECEIVED) {
			return *opened;
		}
		// the handshake's own timeout (connect_timeout) ends it as CLOSED
		const waiters::Object objects[] = {waiters::of(connection)};
		static_cast<void>(waiters::wait(objects, start, 0xFFFFFFFF, [&] {
			const auto now = stack::tcp().status(connection);
			return !now || (now->state != tcp::State::SYN_SENT && now->state != tcp::State::SYN_RECEIVED);
		}));
	}
}

std::expected<std::uint32_t, TcpError> send(const Connection connection, const std::span<const std::byte> data,
	const std::uint32_t timeout_ms)
{
	const auto start = uptime::milliseconds();
	for (;;) {
		stack::step();	// what the cards hold first (acknowledgements make room), also with a timeout of 0
		const auto taken = stack::tcp().send(connection, data, uptime::milliseconds());
		if (!taken) {
			return std::unexpected{taken.error()};
		}
		if (*taken > 0 || data.empty()) {
			stack::step();	// out it goes
			return *taken;
		}
		const waiters::Object objects[] = {waiters::of(connection)};
		if (!waiters::wait(objects, start, timeout_ms, [&] {
			const auto now = stack::tcp().status(connection);
			return !now || now->writable > 0 || now->state == tcp::State::CLOSED;
		})) {
			return std::unexpected{TcpError::TIMED_OUT};
		}
	}
}

std::expected<std::uint32_t, TcpError> receive(const Connection connection, const std::span<std::byte> buffer,
	const std::uint32_t timeout_ms)
{
	if (buffer.empty()) {
		return std::unexpected{TcpError::BAD_ARGUMENTS};
	}
	const auto start = uptime::milliseconds();
	for (;;) {
		stack::step();	// what the cards hold first, also with a timeout of 0 (poll, select)
		const auto read = stack::tcp().receive(connection, buffer, uptime::milliseconds());
		if (!read) {
			return std::unexpected{read.error()};
		}
		if (*read > 0) {
			stack::step();	// a window update, maybe
			return *read;
		}
		const auto status = stack::tcp().status(connection);
		if (status && status->has_peer_closed && status->readable == 0) {
			return 0;	// the end
		}
		const waiters::Object objects[] = {waiters::of(connection)};
		if (!waiters::wait(objects, start, timeout_ms, [&] {
			const auto now = stack::tcp().status(connection);
			return !now || now->readable > 0 || now->has_peer_closed || now->state == tcp::State::CLOSED;
		})) {
			return std::unexpected{TcpError::TIMED_OUT};
		}
	}
}

bool close(const Connection connection)
{
	const bool was_open = stack::tcp().close(connection, uptime::milliseconds());
	stack::step();
	return was_open;
}

bool abort(const Connection connection)
{
	const bool was_open = stack::tcp().abort(connection, uptime::milliseconds());
	stack::step();
	return was_open;
}

TcpSettingsInfo settings()
{
	const auto &settings = stack::tcp().settings();
	TcpSettingsInfo info{};
	std::uint32_t *field = &info.connect_timeout;
	for (const auto &setting : tcp::setting_descriptions()) {
		*field++ = settings.*setting.member;	// TcpSettingsInfo has them in this order
	}
	return info;
}

} // namespace netstack::connections
