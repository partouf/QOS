// The ring 0 module netsockets: sockets over the module netstack
// (interface: qos/modules/netsockets.h). This file is the exports; the
// table of sockets is sockets.h. A socket belongs to the program that
// opened it (programs::current(); programs::NONE for a module): only it
// can send on or close it. The module subscribes to programs::TOPIC and
// closes an ended program's sockets at the start of its next call, as
// channels does with its connections.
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
		if (event.kind == programs::ENDED) {
			sockets->close_all(event.key);
		}
	}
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
	case netstack::SendResult::BAD_ARGUMENTS:
		break;
	}
	return SendResult::DEVICE_REFUSED;
}

std::uint32_t init(const qos::module_api::Environment &)
{
	sockets = new SocketTable;
	mailbox = events::new_mailbox();
	return mailbox == events::NONE || events::subscribe(mailbox, events::find_topic(programs::TOPIC), events::ANY) == events::NONE
		? 1 : 0;
}

} // namespace netsockets::detail

std::uint32_t netsockets::open_client(const std::string_view driver, const std::span<const char> setup)
{
	detail::close_ended();
	ClientSetup given;
	if (setup.size() != sizeof(given)) {
		return static_cast<std::uint32_t>(Socket::NONE);
	}
	memcpy(&given, setup.data(), sizeof(given));
	const auto socket = detail::sockets->open(programs::current(), driver, given);
	return static_cast<std::uint32_t>(socket.value_or(Socket::NONE));
}

std::uint32_t netsockets::send(const std::uint32_t socket, const std::span<const char> message)
{
	detail::close_ended();
	const auto found = detail::sockets->find(static_cast<Socket>(socket), programs::current());
	if (!found) {
		return static_cast<std::uint32_t>(SendResult::NO_SOCKET);
	}
	const auto &remote = found->remote;
	const netstack::UdpRoute route{.local_port = found->local_port, .remote_port = remote.port,
		.remote_address = {{remote.address.octets[0], remote.address.octets[1], remote.address.octets[2],
			remote.address.octets[3]}}};
	const auto result = netstack::send_udp(found->driver_view(), found->device, route, std::as_bytes(message));
	return static_cast<std::uint32_t>(detail::result_of(result));
}

bool netsockets::close(const std::uint32_t socket)
{
	detail::close_ended();
	return detail::sockets->close(static_cast<Socket>(socket), programs::current());
}

namespace netsockets::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::string_view, std::span<const char>)>(
		netsockets::open_client)>("open_client"),
	qos::module_api::export_function<static_cast<std::uint32_t (*)(std::uint32_t, std::span<const char>)>(
		netsockets::send)>("send"),
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t)>(netsockets::close)>("close"),
};

} // namespace netsockets::detail

QOS_MODULE("netsockets", netsockets::detail::EXPORTS, netsockets::detail::init);
