#pragma once

// One syslog message as RFC 5424 writes it:
//
//   <PRI>1 TIMESTAMP HOSTNAME APP-NAME PROCID MSGID STRUCTURED-DATA MSG
//   <14>1 2026-12-07T01:21:10.839Z qos logger 7 - - hello
//
// PRI is facility * 8 + severity; an unknown field is "-"; the header's
// fields are printable ASCII without spaces (others become '_'), each cut
// to the RFC's length; no structured data; the message as given, cut so
// the whole fits max_size bytes. Pure text: the caller gives the time and
// the process.

#include "syslog/syslog.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace syslog::message {

struct Timestamp {	// UTC
	std::uint16_t year;
	std::uint8_t month;	// 1-12
	std::uint8_t day;
	std::uint8_t hour;
	std::uint8_t minute;
	std::uint8_t second;
	std::uint16_t millisecond;
};

struct Header {
	Facility facility = Facility::USER;
	Severity severity = Severity::INFORMATIONAL;
	std::optional<Timestamp> timestamp;
	std::string_view hostname;
	std::string_view app_name;
	std::optional<std::uint32_t> process;
	std::string_view message_id;
};

[[nodiscard]] std::string format(const Header &header, std::string_view message, std::uint32_t max_size);

// How much of text one message carries when room bytes are left after the
// header: all of it if it fits, else at most room, not cutting a UTF-8
// character in two
[[nodiscard]] std::size_t piece_length(std::string_view text, std::size_t room);

} // namespace syslog::message
