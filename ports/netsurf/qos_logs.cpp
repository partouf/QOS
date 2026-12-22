/*
 * QOS: the console log and the network log (desktop/qos_logs.h), streamed
 * to a syslog server (libsyslog, UDP) given by the option syslog
 * ("HOST[:PORT]", HOST an IPv4 address or a name): the app name netsurf-console for
 * scripts' messages and uncaught errors, netsurf-net for fetches.
 */

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>

#include <syslog/syslog.h>

#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <time.h>

extern "C" {
#include "utils/nsoption.h"
#include "desktop/qos_logs.h"
}

namespace qos_logs::detail {

/* "HOST[:PORT]": HOST an IPv4 address or a name (resolved once, by DNS) */
std::optional<netsockets::Endpoint> parse_server(std::string_view text)
{
	netsockets::Endpoint server{.address = {}, .port = syslog::DEFAULT_PORT};
	const auto colon = text.rfind(':');
	if (colon != std::string_view::npos) {
		const std::string port_text{text.substr(colon + 1)};
		char *end = nullptr;
		const unsigned long port = std::strtoul(port_text.c_str(), &end, 10);
		if (port_text.empty() || *end != '\0' || port == 0 || port > 65535) {
			return std::nullopt;
		}
		server.port = static_cast<std::uint16_t>(port);
		text = text.substr(0, colon);
	}
	const std::string host{text};
	addrinfo hints{};
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_DGRAM;
	addrinfo *found = nullptr;
	if (host.empty() || getaddrinfo(host.c_str(), nullptr, &hints, &found) != 0 || found == nullptr) {
		return std::nullopt;
	}
	const auto *address = reinterpret_cast<const sockaddr_in *>(found->ai_addr);
	const auto value = ntohl(address->sin_addr.s_addr);
	for (int i = 0; i < 4; i++) {
		server.address.octets[i] = static_cast<std::uint8_t>(value >> (24 - 8 * i));
	}
	freeaddrinfo(found);
	return server;
}

constexpr double RETRY_SECONDS = 2.0;

/* The logger of an app name, opened at its first message (none if the
 * option is unset or invalid, or no socket). One that failed to open (no
 * network or DNS yet at startup) is tried again RETRY_SECONDS later. */
const syslog::Logger *logger(std::optional<syslog::Logger> &logger, double &tried_at, std::string_view app_name)
{
	if (logger) {
		return &*logger;
	}
	const double now = qos_log_seconds();
	if (tried_at >= 0 && now - tried_at < RETRY_SECONDS) {
		return nullptr;
	}
	tried_at = now;
	const char *option = nsoption_charp(syslog);
	if (option == nullptr || option[0] == '\0') {
		return nullptr;
	}
	if (const auto server = parse_server(option)) {
		if (auto opened = syslog::Logger::open({.server = *server, .app_name = app_name})) {
			logger.emplace(std::move(*opened));
			return &*logger;
		}
	}
	return nullptr;
}

syslog::Severity severity_of(std::string_view kind)
{
	if (kind == "error" || kind == "uncaught") {
		return syslog::Severity::ERROR;
	}
	if (kind == "warn") {
		return syslog::Severity::WARNING;
	}
	if (kind == "debug") {
		return syslog::Severity::DEBUG;
	}
	return syslog::Severity::INFORMATIONAL;
}

} // namespace qos_logs::detail

/* exported interface documented in desktop/qos_logs.h */
double qos_log_seconds(void)
{
	static double start;
	timespec now{};
	clock_gettime(CLOCK_MONOTONIC, &now);
	const double seconds = static_cast<double>(now.tv_sec) + static_cast<double>(now.tv_nsec) / 1e9;
	if (start == 0) {
		start = seconds;
	}
	return seconds - start;
}

/* exported interface documented in desktop/qos_logs.h */
void qos_log_console(const char *kind, const char *msg, size_t length)
{
	static std::optional<syslog::Logger> console;
	static double tried_at = -1;
	const auto *logger = qos_logs::detail::logger(console, tried_at, "netsurf-console");
	if (logger == nullptr) {
		return;
	}
	char head[48];
	const int head_length = std::snprintf(head, sizeof head, "%.3f %s: ", qos_log_seconds(), kind);
	std::string line(head, static_cast<std::size_t>(head_length));
	line.append(msg, length);
	logger->log(qos_logs::detail::severity_of(kind), line);
}

/* exported interface documented in desktop/qos_logs.h */
void qos_log_net(const char *fmt, ...)
{
	static std::optional<syslog::Logger> net;
	static double tried_at = -1;
	const auto *logger = qos_logs::detail::logger(net, tried_at, "netsurf-net");
	if (logger == nullptr) {
		return;
	}
	char head[32];
	const int head_length = std::snprintf(head, sizeof head, "%.3f ", qos_log_seconds());
	va_list args;
	va_start(args, fmt);
	va_list measure;
	va_copy(measure, args);
	const int length = std::vsnprintf(nullptr, 0, fmt, measure);
	va_end(measure);
	std::string line(head, static_cast<std::size_t>(head_length));
	if (length > 0) {
		line.resize(line.size() + static_cast<std::size_t>(length) + 1);
		std::vsnprintf(line.data() + head_length, static_cast<std::size_t>(length) + 1, fmt, args);
		line.pop_back();
	}
	va_end(args);
	logger->info(line);
}

namespace qos_logs::detail {

double rebox_seconds;
unsigned int rebox_count;

} // namespace qos_logs::detail

/* exported interface documented in desktop/qos_logs.h */
void qos_log_note_rebox(double seconds)
{
	qos_logs::detail::rebox_seconds += seconds;
	qos_logs::detail::rebox_count++;
}

/* exported interface documented in desktop/qos_logs.h */
void qos_log_take_reboxes(double *seconds, unsigned int *count)
{
	*seconds = qos_logs::detail::rebox_seconds;
	*count = qos_logs::detail::rebox_count;
	qos_logs::detail::rebox_seconds = 0;
	qos_logs::detail::rebox_count = 0;
}

