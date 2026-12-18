// tcptest: TCP through stream sockets of the module netsockets, both ways (one program: bin
// has room for 25 files).
//
//   tcptest echo PORT [COUNT [PAUSE]]     a listener on PORT of every
//       address of this host: accepts COUNT connections (default 1), one
//       after the other, and sends back everything each sends until it
//       closes; with PAUSE, waits that many milliseconds before reading
//       each (its receive window closes meanwhile)
//   tcptest send ADDRESS PORT SIZE    connects to ADDRESS (a.b.c.d) PORT,
//       sends SIZE bytes of a known pattern (byte i is (i * 7 + i / 256)
//       modulo 256), reads what comes back until the other side closes,
//       prints how much and its FNV-1a hash (32 bits), and closes
//   tcptest leave PORT    accepts one connection on PORT, reads what comes
//       first, and ends without closing it or the listener (netsockets and
//       netstack reset what an ended program left open)
//   tcptest bounce ADDRESS PORT SIZE COUNT    COUNT connections one after
//       the other to an echo server: each sends SIZE bytes of the pattern
//       while reading them back, checks them, and closes first (so this
//       side goes through TIME-WAIT)
//
// Exits with 0 when all went, 1 for bad arguments, 2 if it can't listen or
// connect, 3 if nothing came within a minute or a connection failed.
#include "qos/modules/netsockets.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <time.h>

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace tcptest::detail {

constexpr std::uint32_t ACCEPT_WAIT = 60000;	// milliseconds
constexpr std::uint32_t WAIT = 30000;		// for each send or receive
constexpr std::uint32_t FNV_OFFSET = 2166136261u;
constexpr std::uint32_t FNV_PRIME = 16777619u;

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

// Send all of data; whether it all went
bool send_all(const netsockets::Stream connection, std::span<const std::byte> data)
{
	while (!data.empty()) {
		const auto sent = netsockets::write(connection, data, WAIT);
		if (!sent) {
			qos::runtime::println("tcptest: sending failed ({})", static_cast<std::uint32_t>(sent.error()));
			return false;
		}
		data = data.subspan(*sent);
	}
	return true;
}

// Echo one connection to its end; how many bytes, nothing if it failed
std::optional<std::uint64_t> echo(const netsockets::Stream connection)
{
	std::byte buffer[4096];
	std::uint64_t total = 0;
	for (;;) {
		const auto received = netsockets::read(connection, buffer, WAIT);
		if (!received) {
			qos::runtime::println("tcptest: receiving failed ({})", static_cast<std::uint32_t>(received.error()));
			return std::nullopt;
		}
		if (*received == 0) {
			return total;
		}
		if (!send_all(connection, std::span{buffer}.first(*received))) {
			return std::nullopt;
		}
		total += *received;
	}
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

std::byte pattern_at(const std::uint64_t index)
{
	return static_cast<std::byte>(index * 7 + index / 256);
}

// Send size bytes of the pattern; whether all went
bool send_pattern(const netsockets::Stream connection, const std::uint64_t size)
{
	std::byte chunk[4096];
	std::uint64_t sent = 0;
	while (sent < size) {
		const auto length = size - sent < sizeof(chunk) ? static_cast<std::size_t>(size - sent) : sizeof(chunk);
		for (std::size_t i = 0; i < length; ++i) {
			chunk[i] = pattern_at(sent + i);
		}
		auto rest = std::span<const std::byte>{chunk, length};
		while (!rest.empty()) {
			const auto taken = netsockets::write(connection, rest, WAIT);
			if (!taken) {
				qos::runtime::println("tcptest: sending failed ({})", static_cast<std::uint32_t>(taken.error()));
				return false;
			}
			rest = rest.subspan(*taken);
		}
		sent += length;
	}
	return true;
}

void pause_for(const std::uint32_t milliseconds)
{
	const timespec duration{.tv_sec = milliseconds / 1000, .tv_nsec = static_cast<long>(milliseconds % 1000) * 1000000};
	nanosleep(&duration, nullptr);
}

// One connection of bounce: whether the echo came back right
bool bounce_once(const netsockets::Address address, const std::uint16_t port, const std::uint64_t size)
{
	const auto connected = netsockets::connect({.remote = {.address = address, .port = port}, .local = {}, .timeout_ms = 0});
	if (!connected) {
		qos::runtime::println("tcptest: can't connect ({})", static_cast<std::uint32_t>(connected.error()));
		return false;
	}
	const auto connection = connected->stream;
	std::byte chunk[4096];
	std::uint64_t sent = 0;
	std::uint64_t received = 0;
	std::uint64_t wrong = 0;
	while (received < size) {
		if (sent < size) {
			const auto length = size - sent < sizeof(chunk) ? static_cast<std::size_t>(size - sent) : sizeof(chunk);
			for (std::size_t i = 0; i < length; ++i) {
				chunk[i] = pattern_at(sent + i);
			}
			const auto taken = netsockets::write(connection, std::span{chunk}.first(length), 0);
			if (!taken && taken.error() != netsockets::StreamError::TIMED_OUT) {
				qos::runtime::println("tcptest: sending failed ({})", static_cast<std::uint32_t>(taken.error()));
				netsockets::abort_stream(connection);
				return false;
			}
			sent += taken.value_or(0);
		}
		const auto count = netsockets::read(connection, chunk, sent < size ? 0 : WAIT);
		if (!count && count.error() != netsockets::StreamError::TIMED_OUT) {
			qos::runtime::println("tcptest: receiving failed ({})", static_cast<std::uint32_t>(count.error()));
			netsockets::abort_stream(connection);
			return false;
		}
		if (count && *count == 0) {
			break;	// closed early
		}
		for (std::uint32_t i = 0; i < count.value_or(0); ++i) {
			wrong += chunk[i] != pattern_at(received + i) ? 1 : 0;
		}
		received += count.value_or(0);
	}
	netsockets::close_stream(connection);
	qos::runtime::println("tcptest: port {}: {} bytes sent, {} back, {} wrong", connected->local.port, sent, received, wrong);
	return received == size && wrong == 0;
}

int bounce(const std::span<const std::string_view> arguments)
{
	const auto address = arguments.size() == 4 ? address_of(arguments[0]) : std::nullopt;
	const auto port = arguments.size() == 4 ? number_of<std::uint16_t>(arguments[1]) : std::nullopt;
	const auto size = arguments.size() == 4 ? number_of<std::uint64_t>(arguments[2]) : std::nullopt;
	const auto count = arguments.size() == 4 ? number_of<std::uint32_t>(arguments[3]) : std::nullopt;
	if (!address || !port || *port == 0 || !size || !count) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: tcptest bounce ADDRESS PORT SIZE COUNT");
		return 1;
	}
	std::uint32_t good = 0;
	for (std::uint32_t i = 0; i < *count; ++i) {
		good += bounce_once(*address, *port, *size) ? 1 : 0;
	}
	qos::runtime::println("tcptest: {} of {} connections bounced right", good, *count);
	return good == *count ? 0 : 3;
}

int leave(const std::span<const std::string_view> arguments)
{
	const auto port = arguments.size() == 1 ? number_of<std::uint16_t>(arguments[0]) : std::nullopt;
	if (!port || *port == 0) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: tcptest leave PORT");
		return 1;
	}
	const auto listener = netsockets::listen({.local = {.address = {}, .port = *port}, .backlog = 0});
	if (!listener) {
		return 2;
	}
	const auto accepted = netsockets::accept(*listener, ACCEPT_WAIT);
	if (!accepted) {
		return 3;
	}
	std::byte buffer[256];
	const auto count = netsockets::read(accepted->stream, buffer, WAIT);
	qos::runtime::println("tcptest: {} bytes read, leaving without closing", count.value_or(0));
	return 0;
}

int serve(const std::span<const std::string_view> arguments)
{
	const auto port = arguments.empty() ? std::nullopt : number_of<std::uint16_t>(arguments[0]);
	const auto count = arguments.size() > 1 ? number_of<std::uint32_t>(arguments[1]) : std::optional<std::uint32_t>{1};
	const auto pause = arguments.size() > 2 ? number_of<std::uint32_t>(arguments[2]) : std::optional<std::uint32_t>{0};
	if (arguments.size() > 3 || !port || *port == 0 || !count || !pause) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: tcptest echo PORT [COUNT [PAUSE]]");
		return 1;
	}
	const auto listener = netsockets::listen({.local = {.address = {}, .port = *port}, .backlog = 0});
	if (!listener) {
		qos::runtime::println(qos::runtime::stream::err(), "tcptest: can't listen on port {}: error {}", *port,
			static_cast<std::uint32_t>(listener.error()));
		return 2;
	}
	qos::runtime::println("tcptest: listening on port {}", *port);
	qos::runtime::stream::out().flush();
	int result = 0;
	for (std::uint32_t i = 0; i < *count && result == 0; ++i) {
		const auto accepted = netsockets::accept(*listener, ACCEPT_WAIT);
		if (!accepted) {
			qos::runtime::println("tcptest: no connection ({})", static_cast<std::uint32_t>(accepted.error()));
			result = 3;
			break;
		}
		const auto &from = accepted->remote;
		pause_for(*pause);
		const auto echoed = echo(accepted->stream);
		if (echoed) {
			qos::runtime::println("tcptest: {} bytes echoed to {}.{}.{}.{}:{}", *echoed, from.address.octets[0],
				from.address.octets[1], from.address.octets[2], from.address.octets[3], from.port);
			netsockets::close_stream(accepted->stream);
		} else {
			netsockets::abort_stream(accepted->stream);
			result = 3;
		}
		qos::runtime::stream::out().flush();
	}
	netsockets::close_listener(*listener);
	return result;
}

int send(const std::span<const std::string_view> arguments)
{
	const auto address = arguments.size() == 3 ? address_of(arguments[0]) : std::nullopt;
	const auto port = arguments.size() == 3 ? number_of<std::uint16_t>(arguments[1]) : std::nullopt;
	const auto size = arguments.size() == 3 ? number_of<std::uint64_t>(arguments[2]) : std::nullopt;
	if (!address || !port || *port == 0 || !size) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: tcptest send ADDRESS PORT SIZE");
		return 1;
	}
	const auto connected = netsockets::connect({.remote = {.address = *address, .port = *port}, .local = {}, .timeout_ms = 0});
	if (!connected) {
		qos::runtime::println("tcptest: can't connect ({})", static_cast<std::uint32_t>(connected.error()));
		return 2;
	}
	const auto connection = connected->stream;
	qos::runtime::println("tcptest: connected from port {}", connected->local.port);
	qos::runtime::stream::out().flush();
	if (!send_pattern(connection, *size)) {
		netsockets::abort_stream(connection);
		return 3;
	}
	std::byte buffer[4096];
	std::uint64_t received = 0;
	std::uint32_t hash = FNV_OFFSET;
	for (;;) {
		const auto count = netsockets::read(connection, buffer, WAIT);
		if (!count) {
			qos::runtime::println("tcptest: receiving failed ({})", static_cast<std::uint32_t>(count.error()));
			netsockets::abort_stream(connection);
			return 3;
		}
		if (*count == 0) {
			break;
		}
		for (std::uint32_t i = 0; i < *count; ++i) {
			hash = (hash ^ std::to_integer<std::uint32_t>(buffer[i])) * FNV_PRIME;
		}
		received += *count;
	}
	netsockets::close_stream(connection);
	qos::runtime::println("tcptest: sent {} bytes, received {} bytes, FNV-1a {:08x}", *size, received, hash);
	return 0;
}

} // namespace tcptest::detail

int main()
{
	namespace detail = tcptest::detail;
	const auto arguments = qos::runtime::arguments();
	const std::vector<std::string_view> rest(arguments.size() > 0 ? arguments.begin() + 1 : arguments.end(),
		arguments.end());
	if (arguments[0] == "echo") {
		return detail::serve(rest);
	}
	if (arguments[0] == "send") {
		return detail::send(rest);
	}
	if (arguments[0] == "leave") {
		return detail::leave(rest);
	}
	if (arguments[0] == "bounce") {
		return detail::bounce(rest);
	}
	qos::runtime::println(qos::runtime::stream::err(), "usage: tcptest echo|send|bounce|leave ...");
	return 1;
}
