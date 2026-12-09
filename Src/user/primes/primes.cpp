// primes FROM TO: count the primes in [FROM, TO] (decimal), print
// "primes FROM-TO: COUNT" and exit with the count, so that whoever started
// it gets the result with programs::ENDED (data[0]) without reading
// anything. Several of them on several processors split a range between
// them (the test in mods/startup). Exits with 0xFFFFFFFF for bad arguments.
// Gives its core away every YIELD_EVERY numbers (the system call YIELD): on
// a shared core (Docs/Cooperative.md) the other programs there would
// otherwise stand still until it is done.
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/system_call.h"

#include <charconv>
#include <cstdint>
#include <string_view>

namespace primes::detail {

constexpr int BAD_ARGUMENTS = -1;	// exit code 0xFFFFFFFF: no count is that large
constexpr std::uint32_t YIELD_EVERY = 4096;	// numbers: well under a millisecond each time on the E-350

bool parse(const std::string_view text, std::uint32_t &value)
{
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
	return error == std::errc{} && end == text.data() + text.size() && !text.empty();
}

// Trial division by 2 and the odd numbers up to the square root
bool is_prime(const std::uint32_t n)
{
	if (n < 2) {
		return false;
	}
	if (n % 2 == 0) {
		return n == 2;
	}
	for (std::uint32_t divisor = 3; divisor <= n / divisor; divisor += 2) {
		if (n % divisor == 0) {
			return false;
		}
	}
	return true;
}

} // namespace primes::detail

int main()
{
	const auto arguments = qos::runtime::arguments();
	std::uint32_t from = 0;
	std::uint32_t to = 0;
	if (arguments.size() != 2 || !primes::detail::parse(arguments[0], from) || !primes::detail::parse(arguments[1], to)
		|| from > to) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: primes FROM TO (decimal, FROM <= TO)");
		return primes::detail::BAD_ARGUMENTS;
	}
	std::uint32_t count = 0;
	for (std::uint32_t n = from; ; ++n) {
		count += primes::detail::is_prime(n) ? 1 : 0;
		if (n == to) {	// also for TO = 0xFFFFFFFF
			break;
		}
		if (n % primes::detail::YIELD_EVERY == 0) {
			qos::runtime::system_call(qos::syscall::YIELD, 0);
		}
	}
	qos::runtime::println("primes {}-{}: {}", from, to, count);
	return static_cast<int>(count);
}
