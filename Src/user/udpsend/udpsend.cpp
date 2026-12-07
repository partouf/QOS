// udpsend DRIVER DEVICE ADDRESS PORT MESSAGE...: sends the message (the
// arguments after PORT, separated by spaces) as one UDP datagram through a
// client socket of the module netsockets, on the network device DEVICE of
// the driver module DRIVER, to ADDRESS (a.b.c.d) port PORT, and says how it
// went. Exits with 0 when it was sent, 1 for bad arguments, 2 if no
// socket could be opened, 3 if sending failed.
//
//   udpsend e1000 0 10.0.2.2 5555 hello from QOS
#include "qos/modules/netsockets.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

using namespace std::literals;

namespace udpsend::detail {

template <typename Number>
std::optional<Number> number_of(const std::string_view text)
{
	Number value{};
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
	if (error != std::errc{} || end != text.data() + text.size()) {
		return std::nullopt;
	}
	return value;
}

std::optional<netsockets::Address> address_of(std::string_view text)
{
	netsockets::Address address{};
	for (std::uint32_t i = 0; i < 4; ++i) {
		const auto dot = text.find('.');
		if ((i < 3) == (dot == std::string_view::npos)) {
			return std::nullopt;
		}
		const auto octet = number_of<std::uint8_t>(text.substr(0, dot));
		if (!octet) {
			return std::nullopt;
		}
		address.octets[i] = *octet;
		text = i < 3 ? text.substr(dot + 1) : std::string_view{};
	}
	return address;
}

std::string_view name_of(const netsockets::SendResult result)
{
	switch (result) {
	case netsockets::SendResult::SENT:
		return "sent"sv;
	case netsockets::SendResult::NO_INTERFACE:
		return "the device has no interface (not configured)"sv;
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
	const auto arguments = qos::runtime::arguments();
	auto &err = qos::runtime::stream::err();
	const auto device = detail::number_of<std::uint32_t>(arguments[1]);
	const auto address = detail::address_of(arguments[2]);
	const auto port = detail::number_of<std::uint16_t>(arguments[3]);
	if (arguments.size() < 5 || !device || !address || !port) {
		qos::runtime::println(err, "usage: udpsend DRIVER DEVICE ADDRESS PORT MESSAGE...");
		return 1;
	}
	std::string message;
	for (std::uint32_t i = 4; i < arguments.size(); ++i) {
		message += i == 4 ? ""sv : " "sv;
		message += arguments[i];
	}
	const auto driver = arguments[0];
	const auto socket = netsockets::open_client(driver, {.device = *device, .remote = {.address = *address, .port = *port},
		.local_port = 0});
	if (socket == netsockets::Socket::NONE) {
		qos::runtime::println(err, "udpsend: no socket on {} device {}", driver, *device);
		return 2;
	}
	const auto result = netsockets::send(socket, std::as_bytes(std::span{message}));
	netsockets::close(socket);
	qos::runtime::println("udpsend: {} bytes to {}.{}.{}.{}:{} through {} {}: {}", message.size(), address->octets[0],
		address->octets[1], address->octets[2], address->octets[3], *port, driver, *device, detail::name_of(result));
	return result == netsockets::SendResult::SENT ? 0 : 3;
}
