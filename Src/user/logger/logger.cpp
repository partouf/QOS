// logger [-p SEVERITY] ADDRESS PORT MESSAGE...: sends the message (the
// arguments after PORT, separated by spaces) to the syslog server at
// ADDRESS (a.b.c.d) and PORT through libsyslog, as the program "logger",
// with SEVERITY one of emerg, alert, crit, err, warning, notice, info (the
// default), debug. Exits with 0 when it was sent, 1 for bad arguments, 2
// without a logger (no socket), 3 if sending failed.
//
//   logger -p warning 10.0.2.2 514 disk almost full
#include "syslog/syslog.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <charconv>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

using namespace std::literals;

namespace logger::detail {

struct SeverityName {
	std::string_view name;
	syslog::Severity severity;
};

constexpr SeverityName SEVERITIES[] = {
	{"emerg", syslog::Severity::EMERGENCY},
	{"alert", syslog::Severity::ALERT},
	{"crit", syslog::Severity::CRITICAL},
	{"err", syslog::Severity::ERROR},
	{"warning", syslog::Severity::WARNING},
	{"notice", syslog::Severity::NOTICE},
	{"info", syslog::Severity::INFORMATIONAL},
	{"debug", syslog::Severity::DEBUG},
};

std::optional<syslog::Severity> severity_of(const std::string_view name)
{
	for (const auto &known : SEVERITIES) {
		if (known.name == name) {
			return known.severity;
		}
	}
	return std::nullopt;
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

} // namespace logger::detail

int main()
{
	namespace detail = logger::detail;
	auto &err = qos::runtime::stream::err();
	const auto arguments = qos::runtime::arguments();
	const bool has_severity = arguments[0] == "-p"sv;
	const auto severity = has_severity ? detail::severity_of(arguments[1]) : std::optional{syslog::Severity::INFORMATIONAL};
	const std::uint32_t server = has_severity ? 2 : 0;	// ADDRESS
	const auto address = detail::address_of(arguments[server]);
	const auto port = detail::number_of<std::uint16_t>(arguments[server + 1]);
	const std::uint32_t first = server + 2;	// MESSAGE
	if (!severity || !address || !port || arguments.size() <= first) {
		qos::runtime::println(err,
			"usage: logger [-p emerg|alert|crit|err|warning|notice|info|debug] ADDRESS PORT MESSAGE...");
		return 1;
	}
	std::string message;
	for (std::uint32_t i = first; i < arguments.size(); ++i) {
		message += i == first ? ""sv : " "sv;
		message += arguments[i];
	}
	const auto log = syslog::Logger::open({.server = {.address = *address, .port = *port}, .app_name = "logger"});
	if (!log) {
		qos::runtime::println(err, "logger: no socket");
		return 2;
	}
	if (log->log(*severity, message) != netsockets::SendResult::SENT) {
		qos::runtime::println(err, "logger: not sent");
		return 3;
	}
	return 0;
}
