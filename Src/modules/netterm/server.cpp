// The terminal server (server.h)
#include "server.h"

#include "telnet.h"

#include "qos/modules/channels.h"
#include "qos/modules/netstack.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace netterm::server::detail {

constexpr std::uint32_t POLL = 20;		// milliseconds waiting for input between sending output
constexpr std::uint32_t POLL_ALONE = 200;	// without a client: its output waits for one, a new one this long
constexpr std::uint32_t SEND_WAIT = 1000;	// for room to send to the telnet client
constexpr std::uint16_t TELNET_BACKLOG = 1;

// A telnet client: its connection and the state of what it sends
struct TelnetClient {
	netstack::Connection connection = netstack::Connection::NONE;
	telnet::Session session;
};

// Send all of text to the client; whether it all went
bool send_all(const netstack::Connection connection, std::string_view text)
{
	while (!text.empty()) {
		const auto sent = netstack::tcp_send(connection, std::as_bytes(std::span{text.data(), text.size()}), SEND_WAIT);
		if (!sent) {
			return false;
		}
		text.remove_prefix(*sent);
	}
	return true;
}

// Take a new telnet connection, if one came: it replaces the old client
void accept_client(const netstack::Listener listener, std::optional<TelnetClient> &client)
{
	const auto accepted = netstack::tcp_accept(listener, 0);
	if (!accepted) {
		return;
	}
	if (client) {
		netstack::tcp_close(client->connection);
	}
	client = TelnetClient{.connection = accepted->connection, .session = {}};
}

// What the telnet client sent, into the terminal; the client is dropped
// when it closed or failed
void read_client(std::optional<TelnetClient> &client, const channels::Terminal terminal)
{
	char input[netstack::MAX_UDP_PAYLOAD];
	while (client) {
		const auto count = netstack::tcp_receive(client->connection, std::as_writable_bytes(std::span{input}), 0);
		if (!count && count.error() == netstack::TcpError::TIMED_OUT) {
			return;
		}
		if (!count || *count == 0) {
			netstack::tcp_close(client->connection);	// gone, or it closed: so does this side
			client.reset();
			return;
		}
		const auto received = client->session.receive(std::span<const char>{input, *count});
		if (!received.answer.empty() && !send_all(client->connection, received.answer)) {
			netstack::tcp_abort(client->connection);
			client.reset();
			return;
		}
		if (!received.lines.empty()) {
			static_cast<void>(channels::inject(terminal, received.lines));	// what it can't take is lost, as typed too fast
		}
	}
}

} // namespace netterm::server::detail

namespace netterm::server {

bool run(const std::uint16_t port, const std::uint16_t telnet_port, const channels::Terminal terminal)
{
	const auto binding = netstack::bind({.local = {.address = {}, .port = port},
		.has_remote = false, .reserved = 0, .remote = {}});
	if (binding == netstack::Binding::NONE) {
		return false;
	}
	auto listener = netstack::Listener::NONE;
	if (telnet_port != 0) {
		const auto listening = netstack::tcp_listen({.local = {.address = {}, .port = telnet_port},
			.backlog = detail::TELNET_BACKLOG, .send_buffer = 0, .receive_buffer = 0});
		if (!listening) {
			netstack::unbind(binding);
			return false;
		}
		listener = *listening;
	}
	std::optional<netstack::Endpoint> udp_client;
	std::optional<detail::TelnetClient> telnet_client;
	char input[netstack::MAX_UDP_PAYLOAD];
	char output[netstack::MAX_UDP_PAYLOAD];
	for (;;) {
		netstack::ReceivedInfo info{};
		if (netstack::receive_udp(binding, std::as_writable_bytes(std::span{input}), info,
			udp_client || telnet_client ? detail::POLL : detail::POLL_ALONE)
			== netstack::ReceiveResult::RECEIVED) {
			udp_client = info.source;
			static_cast<void>(channels::inject(terminal, std::span<const char>{input, info.size}));	// as typed too fast: lost
		}
		if (listener != netstack::Listener::NONE) {
			detail::accept_client(listener, telnet_client);
			detail::read_client(telnet_client, terminal);
		}
		for (;;) {
			const auto count = channels::take_output(terminal, output);
			if (count == 0) {
				break;
			}
			if (udp_client) {
				static_cast<void>(netstack::send_udp(binding, {.to = *udp_client, .from = {}}, std::as_bytes(std::span{output, count})));	// lost, as UDP may lose it
			}
			if (telnet_client && !detail::send_all(telnet_client->connection, telnet::encode({output, count}))) {
				netstack::tcp_abort(telnet_client->connection);
				telnet_client.reset();
			}
		}
	}
}

} // namespace netterm::server
