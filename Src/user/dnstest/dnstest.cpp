// dnstest NAME...: looks each name up with getaddrinfo (IPv4, canonical
// name asked for: numeric, etc/hosts, then DNS through etc/resolv.conf)
// and prints its addresses, canonical name and how long it took, or why it
// wasn't found. A name written !NAME must not be found. Exits with 0 when
// every name went as expected, 1 otherwise.
//
//   dnstest example.com !no-such-name.invalid
#include <netdb.h>
#include <netinet/in.h>
#include <time.h>

#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

using namespace std::literals;

namespace dnstest::detail {

std::uint64_t milliseconds_now()
{
	timespec now{};
	clock_gettime(CLOCK_MONOTONIC, &now);
	return static_cast<std::uint64_t>(now.tv_sec) * 1000 + static_cast<std::uint64_t>(now.tv_nsec) / 1000000;
}

// Looks name up and prints the result; whether it was found
bool look_up(const std::string_view name)
{
	addrinfo hints{};
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_STREAM;
	hints.ai_flags = AI_CANONNAME;
	addrinfo *found = nullptr;
	const auto start = milliseconds_now();
	const int error = getaddrinfo(std::string{name}.c_str(), nullptr, &hints, &found);
	const auto took = milliseconds_now() - start;
	if (error != 0) {
		qos::runtime::println("dnstest: {}: {} ({}) after {} ms", name, gai_strerror(error), error, took);
		return false;
	}
	std::string addresses;
	for (const auto *entry = found; entry != nullptr; entry = entry->ai_next) {
		std::uint8_t octets[4];
		std::memcpy(octets, &reinterpret_cast<const sockaddr_in *>(entry->ai_addr)->sin_addr.s_addr, 4);
		addresses += addresses.empty() ? ""sv : " "sv;
		addresses += std::to_string(octets[0]) + "." + std::to_string(octets[1]) + "." + std::to_string(octets[2]) + "."
			+ std::to_string(octets[3]);
	}
	qos::runtime::println("dnstest: {}: {} (canonical {}) after {} ms", name, addresses,
		found->ai_canonname != nullptr ? found->ai_canonname : "-", took);
	freeaddrinfo(found);
	return true;
}

} // namespace dnstest::detail

int main()
{
	const auto arguments = qos::runtime::arguments();
	if (arguments.empty()) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: dnstest [!]NAME...");
		return 1;
	}
	bool is_as_expected = true;
	for (const auto argument : arguments) {
		const bool must_fail = argument.starts_with('!');
		const auto name = must_fail ? argument.substr(1) : argument;
		if (dnstest::detail::look_up(name) == must_fail) {
			qos::runtime::println("dnstest: {}: not as expected", name);
			is_as_expected = false;
		}
	}
	return is_as_expected ? 0 : 1;
}
