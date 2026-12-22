#pragma once

// libsyslog (lib/libsyslog.so): log messages over UDP to a syslog server,
// as RFC 5424 has them ("<PRI>1 TIMESTAMP HOSTNAME APP-NAME PROCID MSGID
// - MESSAGE"), through a client socket of the module netsockets. A program
// links it with target_link_libraries(NAME PRIVATE syslog).
//
//   const auto logger = syslog::Logger::open({.server = {.address = {{10, 0, 2, 2}}, .port = syslog::DEFAULT_PORT},
//       .app_name = "myprogram"});
//   if (logger) {
//       logger->info("started");
//       logger->log(syslog::Severity::WARNING, "disk almost full");
//   }
//
// UDP: a message is sent, not delivered for sure (no answer, no retry).

#include "qos/modules/netsockets.h"

#include <cstdint>
#include <expected>
#include <string>
#include <string_view>

namespace syslog {

enum class Severity : std::uint8_t {
	EMERGENCY = 0,
	ALERT = 1,
	CRITICAL = 2,
	ERROR = 3,
	WARNING = 4,
	NOTICE = 5,
	INFORMATIONAL = 6,
	DEBUG = 7,
};

enum class Facility : std::uint8_t {
	KERNEL = 0,
	USER = 1,
	MAIL = 2,
	DAEMON = 3,
	AUTH = 4,
	SYSLOG = 5,
	LOCAL0 = 16,
	LOCAL1 = 17,
	LOCAL2 = 18,
	LOCAL3 = 19,
	LOCAL4 = 20,
	LOCAL5 = 21,
	LOCAL6 = 22,
	LOCAL7 = 23,
};

constexpr std::uint16_t DEFAULT_PORT = 514;

struct Settings {
	netsockets::Endpoint server;
	std::string_view app_name;		// at most 48 characters, no spaces (others become '_')
	Facility facility = Facility::USER;
	std::string_view hostname = "qos";	// as the server shows it
};

enum class OpenError : std::uint8_t {
	NO_SOCKET,		// netsockets gave none (no interface, no free socket)
};

class Logger {
public:
	[[nodiscard]] static std::expected<Logger, OpenError> open(const Settings &settings);

	Logger(Logger &&other) noexcept;
	Logger &operator=(Logger &&other) noexcept;
	Logger(const Logger &) = delete;
	Logger &operator=(const Logger &) = delete;
	~Logger();	// closes the socket

	// Send one message (one longer than a datagram goes as several, in order)
	netsockets::SendResult log(Severity severity, std::string_view message) const;

	netsockets::SendResult error(const std::string_view message) const { return log(Severity::ERROR, message); }
	netsockets::SendResult warning(const std::string_view message) const { return log(Severity::WARNING, message); }
	netsockets::SendResult notice(const std::string_view message) const { return log(Severity::NOTICE, message); }
	netsockets::SendResult info(const std::string_view message) const { return log(Severity::INFORMATIONAL, message); }
	netsockets::SendResult debug(const std::string_view message) const { return log(Severity::DEBUG, message); }

private:
	Logger(netsockets::Socket socket, const Settings &settings);

	netsockets::Socket socket_ = netsockets::Socket::NONE;
	std::string app_name_;
	std::string hostname_;
	Facility facility_ = Facility::USER;
};

} // namespace syslog
