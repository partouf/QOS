// udpecho DRIVER DEVICE PORT [COUNT]: a server socket of the module
// netsockets on PORT of the network device DEVICE of the driver module
// DRIVER; answers each message it receives with "echo: " and the message,
// to whoever sent it, COUNT times (default 1), waiting up to 30 seconds
// for each. Exits with 0 when it answered all, 1 for bad arguments, 2 if
// no socket could be opened, 3 if it waited in vain.
//
//   udpecho e1000 0 7777 3
#include "qos/modules/netsockets.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>

using namespace std::literals;

namespace udpecho::detail {

constexpr std::uint32_t WAIT = 30000;	// milliseconds, per message
constexpr std::string_view PREFIX = "echo: ";

template <typename Number>
std::optional<Number> number_of(const std::string_view text)
{
	Number value{};
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
	if (text.empty() || error != std::errc{} || end != text.data() + text.size()) {
		return std::nullopt;
	}
	return value;
}

} // namespace udpecho::detail

int main()
{
	namespace detail = udpecho::detail;
	const auto arguments = qos::runtime::arguments();
	const auto device = detail::number_of<std::uint32_t>(arguments[1]);
	const auto port = detail::number_of<std::uint16_t>(arguments[2]);
	const auto count = arguments.size() > 3 ? detail::number_of<std::uint32_t>(arguments[3]) : std::optional<std::uint32_t>{1};
	if (arguments.size() < 3 || !device || !port || *port == 0 || !count) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: udpecho DRIVER DEVICE PORT [COUNT]");
		return 1;
	}
	const auto socket = netsockets::open_server(arguments[0], {.device = *device, .local_port = *port, .reserved = 0});
	if (socket == netsockets::Socket::NONE) {
		qos::runtime::println(qos::runtime::stream::err(), "udpecho: no socket on port {}", *port);
		return 2;
	}
	qos::runtime::println("udpecho: listening on port {}", *port);
	char answer[netsockets::MAX_MESSAGE];
	memcpy(answer, detail::PREFIX.data(), detail::PREFIX.size());
	const auto room = std::span{answer}.subspan(detail::PREFIX.size());
	for (std::uint32_t i = 0; i < *count; ++i) {
		const auto received = netsockets::receive(socket, std::as_writable_bytes(room), detail::WAIT);
		if (!received) {
			qos::runtime::println("udpecho: nothing received");
			netsockets::close(socket);
			return 3;
		}
		const auto &from = received->source;
		qos::runtime::println("udpecho: {} bytes from {}.{}.{}.{}:{}: {}", received->size, from.address.octets[0],
			from.address.octets[1], from.address.octets[2], from.address.octets[3], from.port,
			std::string_view{room.data(), received->size});
		netsockets::send_to(socket, from, std::as_bytes(std::span{answer}.first(detail::PREFIX.size() + received->size)));
	}
	netsockets::close(socket);
	return 0;
}
