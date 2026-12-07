// The ring 0 module netterm: a terminal served over UDP (interface
// qos/modules/netterm.h). serve() binds the port in netstack (every
// address), watches the terminal in channels, and loops: a datagram that
// arrives within POLL milliseconds is injected into the terminal and its
// sender becomes the client; whatever the terminal wrote meanwhile goes
// to the client, in datagrams of at most one frame. No session, no login:
// whoever sends is the client.
#include "qos/modules/channels.h"
#include "qos/modules/netstack.h"
#include "qos/modules/netterm.h"
#include "qos/abi/module_api.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace netterm::detail {

constexpr std::uint32_t POLL = 20;	// milliseconds waiting for input between sending output

} // namespace netterm::detail

bool netterm::serve(const std::uint32_t port, const std::uint32_t terminal)
{
	namespace detail = netterm::detail;
	if (port == 0 || port > 0xFFFF || !channels::watch(terminal)) {
		return false;
	}
	const auto binding = netstack::bind({.local = {.address = {}, .port = static_cast<std::uint16_t>(port)},
		.has_remote = false, .reserved = 0, .remote = {}});
	if (binding == netstack::Binding::NONE) {
		return false;
	}
	std::optional<netstack::Endpoint> client;
	char input[netstack::MAX_UDP_PAYLOAD];
	char output[netstack::MAX_UDP_PAYLOAD];
	for (;;) {
		netstack::ReceivedInfo info{};
		if (netstack::receive_udp(binding, std::as_writable_bytes(std::span{input}), info, detail::POLL)
			== netstack::ReceiveResult::RECEIVED) {
			client = info.source;
			channels::inject(terminal, std::span<const char>{input, info.size});
		}
		for (;;) {
			const auto count = channels::take_output(terminal, output);
			if (count == 0) {
				break;
			}
			if (client) {
				netstack::send_udp(binding, {.to = *client, .from = {}}, std::as_bytes(std::span{output, count}));
			}
		}
	}
}

namespace netterm::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<netterm::serve>("serve"),
};

} // namespace netterm::detail

QOS_MODULE("netterm", netterm::detail::EXPORTS, nullptr);
