// nettermd PORT TERMINAL: serves terminal TERMINAL (of the module
// channels) over UDP on PORT, through the module netterm, for good: what
// a client sends is typed into the terminal, what the terminal shows goes
// back. Exits with 1 for bad arguments, 2 if it can't serve (the port
// taken, no such terminal).
//
//   nettermd 2323 6	(then from the host: nc -u 10.0.2.15 2323, or through QEMU's hostfwd)
#include "qos/modules/netterm.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <charconv>
#include <cstdint>
#include <optional>
#include <string_view>

namespace nettermd::detail {

std::optional<std::uint32_t> number_of(const std::string_view text)
{
	std::uint32_t value{};
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
	if (text.empty() || error != std::errc{} || end != text.data() + text.size()) {
		return std::nullopt;
	}
	return value;
}

} // namespace nettermd::detail

int main()
{
	namespace detail = nettermd::detail;
	const auto arguments = qos::runtime::arguments();
	const auto port = detail::number_of(arguments[0]);
	const auto terminal = detail::number_of(arguments[1]);
	if (arguments.size() != 2 || !port || !terminal) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: nettermd PORT TERMINAL");
		return 1;
	}
	qos::runtime::println("nettermd: terminal {} on UDP port {}", *terminal, *port);
	qos::runtime::stream::out().flush();
	netterm::serve(*port, *terminal);	// returns only if it can't serve
	qos::runtime::println(qos::runtime::stream::err(), "nettermd: can't serve terminal {} on port {}", *terminal, *port);
	return 2;
}
