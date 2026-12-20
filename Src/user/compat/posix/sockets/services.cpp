// Service names and their ports (see services.h)
#include "sockets/services.h"

#include <charconv>
#include <cstdint>
#include <optional>
#include <string_view>

namespace qos::posix::services::detail {

struct Service {
	std::string_view name;
	std::uint16_t port;
};

constexpr Service WELL_KNOWN[] = {
	{"echo", 7}, {"discard", 9}, {"daytime", 13}, {"ftp", 21}, {"ssh", 22}, {"telnet", 23}, {"smtp", 25},
	{"time", 37}, {"domain", 53}, {"tftp", 69}, {"http", 80}, {"pop3", 110}, {"ntp", 123}, {"imap", 143},
	{"https", 443}, {"syslog", 514},
};

} // namespace qos::posix::services::detail

namespace qos::posix::services {

std::optional<std::uint16_t> port_of(const std::string_view service)
{
	namespace detail = qos::posix::services::detail;
	std::uint16_t port = 0;
	const auto [end, error] = std::from_chars(service.data(), service.data() + service.size(), port);
	if (!service.empty() && error == std::errc{} && end == service.data() + service.size()) {
		return port;
	}
	for (const auto &known : detail::WELL_KNOWN) {
		if (known.name == service) {
			return known.port;
		}
	}
	return std::nullopt;
}

std::string_view name_of(const std::uint16_t port)
{
	namespace detail = qos::posix::services::detail;
	for (const auto &known : detail::WELL_KNOWN) {
		if (known.port == port) {
			return known.name;
		}
	}
	return {};
}

} // namespace qos::posix::services
