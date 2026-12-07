// udpsend [--reply] DRIVER DEVICE ADDRESS PORT MESSAGE...: sends the
// message (the arguments after PORT, separated by spaces) as one UDP
// datagram through a client socket of the module netsockets, on the
// network device DEVICE of the driver module DRIVER, to ADDRESS (a.b.c.d)
// port PORT, and says how it went; with --reply it then waits up to two
// seconds for an answer from there and prints it. Exits with 0 when it was
// sent (and answered), 1 for bad arguments, 2 if no socket could be
// opened, 3 if sending failed, 4 without an answer.
//
//   udpsend --reply e1000 0 10.0.2.2 5555 hello from QOS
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
	constexpr std::uint32_t REPLY_TIMEOUT = 2000;	// milliseconds
	const auto arguments = qos::runtime::arguments();
	const bool waits_for_reply = arguments[0] == "--reply"sv;
	const std::uint32_t first = waits_for_reply ? 1 : 0;	// DRIVER
	auto &err = qos::runtime::stream::err();
	const auto device = detail::number_of<std::uint32_t>(arguments[first + 1]);
	const auto address = detail::address_of(arguments[first + 2]);
	const auto port = detail::number_of<std::uint16_t>(arguments[first + 3]);
	if (arguments.size() < first + 5 || !device || !address || !port) {
		qos::runtime::println(err, "usage: udpsend [--reply] DRIVER DEVICE ADDRESS PORT MESSAGE...");
		return 1;
	}
	std::string message;
	for (std::uint32_t i = first + 4; i < arguments.size(); ++i) {
		message += i == first + 4 ? ""sv : " "sv;
		message += arguments[i];
	}
	const auto driver = arguments[first];
	const auto socket = netsockets::open_client(driver, {.device = *device, .remote = {.address = *address, .port = *port},
		.local_port = 0});
	if (socket == netsockets::Socket::NONE) {
		qos::runtime::println(err, "udpsend: no socket on {} device {}", driver, *device);
		return 2;
	}
	const auto result = netsockets::send(socket, std::as_bytes(std::span{message}));
	qos::runtime::println("udpsend: {} bytes to {}.{}.{}.{}:{} through {} {}: {}", message.size(), address->octets[0],
		address->octets[1], address->octets[2], address->octets[3], *port, driver, *device, detail::name_of(result));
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
