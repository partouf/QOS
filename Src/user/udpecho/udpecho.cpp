// udpecho PORT [COUNT [ADDRESS]]: a server socket of the module netsockets
// on PORT of every address of this host (or only ADDRESS, a.b.c.d);
// answers each message it receives with "echo: " and the message, to
// whoever sent it, COUNT times (default 1), waiting up to 30 seconds for
// each; COUNT 0: for good, a quiet 30 seconds included (a machine to test
// the network of). Exits with 0 when it answered all, 1 for bad arguments,
// 2 if no socket could be opened, 3 if it waited in vain.
//
//   udpecho 7777 3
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

std::optional<netsockets::Address> address_of(std::string_view text)
{
	netsockets::Address address{};
	for (std::uint32_t i = 0; i < 4; ++i) {
		const auto dot = text.find('.');
		if ((i < 3) == (dot == std::string_view::npos)) {
			return std::nullopt;
		}
		std::uint8_t octet{};
		const auto part = text.substr(0, dot);
		const auto [end, error] = std::from_chars(part.data(), part.data() + part.size(), octet);
		if (part.empty() || error != std::errc{} || end != part.data() + part.size()) {
			return std::nullopt;
		}
		address.octets[i] = octet;
		text = i < 3 ? text.substr(dot + 1) : std::string_view{};
	}
	return address;
}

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
	const auto port = detail::number_of<std::uint16_t>(arguments[0]);
	const auto count = arguments.size() > 1 ? detail::number_of<std::uint32_t>(arguments[1]) : std::optional<std::uint32_t>{1};
	const auto address = arguments.size() > 2 ? detail::address_of(arguments[2]) : std::optional<netsockets::Address>{netsockets::Address{}};
	if (arguments.empty() || !port || *port == 0 || !count || !address) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: udpecho PORT [COUNT [ADDRESS]]");
		return 1;
	}
	const auto socket = netsockets::open_server({.local = {.address = *address, .port = *port}});
	if (socket == netsockets::Socket::NONE) {
		qos::runtime::println(qos::runtime::stream::err(), "udpecho: no socket on port {}", *port);
		return 2;
	}
	qos::runtime::println("udpecho: listening on port {}", *port);
	char answer[netsockets::MAX_MESSAGE];
	memcpy(answer, detail::PREFIX.data(), detail::PREFIX.size());
	const auto room = std::span{answer}.subspan(detail::PREFIX.size());
	const bool is_forever = *count == 0;
	for (std::uint32_t i = 0; is_forever || i < *count; ++i) {
		const auto received = netsockets::receive(socket, std::as_writable_bytes(room), detail::WAIT);
		if (!received && is_forever) {
			continue;
		}
		if (!received) {
			qos::runtime::println("udpecho: nothing received");
			netsockets::close(socket);
			return 3;
		}
		const auto &from = received->source;
		qos::runtime::println("udpecho: {} bytes from {}.{}.{}.{}:{}: {}", received->size, from.address.octets[0],
			from.address.octets[1], from.address.octets[2], from.address.octets[3], from.port,
			std::string_view{room.data(), received->size});
		// from the address it was sent to (bound to every address, the route might pick another)
		// a reply that can't go is lost, as UDP may lose it
		static_cast<void>(netsockets::send_to(socket, {.to = from, .from = received->local},
			std::as_bytes(std::span{answer}.first(detail::PREFIX.size() + received->size))));
	}
	netsockets::close(socket);
	return 0;
}
