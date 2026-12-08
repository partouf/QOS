// nettermd PORT TERMINAL [TELNET_PORT]: serves terminal TERMINAL (of the
// module channels) over UDP on PORT and, if given, telnet on TELNET_PORT,
// through the module netterm, for good: what a client sends is typed into
// the terminal, what the terminal shows goes back. Exits with 1 for bad
// arguments, 2 if it can't serve (a port taken, no such terminal).
//
//   nettermd 2323 6 23	(then: nc -u 10.0.2.15 2323, or telnet 10.0.2.15; under QEMU through hostfwd)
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
	const auto telnet_port = arguments.size() > 2 ? detail::number_of(arguments[2]) : std::optional<std::uint32_t>{0};
	if (arguments.size() < 2 || arguments.size() > 3 || !port || !terminal || !telnet_port) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: nettermd PORT TERMINAL [TELNET_PORT]");
		return 1;
	}
	if (*telnet_port != 0) {
		qos::runtime::println("nettermd: terminal {} on UDP port {} and telnet port {}", *terminal, *port, *telnet_port);
	} else {
		qos::runtime::println("nettermd: terminal {} on UDP port {}", *terminal, *port);
	}
	qos::runtime::stream::out().flush();
	static_cast<void>(netterm::serve(*port, *telnet_port, *terminal));	// returns only if it can't serve
	qos::runtime::println(qos::runtime::stream::err(), "nettermd: can't serve terminal {} on port {}", *terminal, *port);
	return 2;
}
