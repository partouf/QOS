// A syslog message's text (see message.h)
#include "message.h"

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace syslog::message::detail {

// RFC 5424's lengths
constexpr std::size_t MAX_HOSTNAME = 255;
constexpr std::size_t MAX_APP_NAME = 48;
constexpr std::size_t MAX_MESSAGE_ID = 32;
constexpr std::string_view NIL = "-";
constexpr std::string_view VERSION = "1";

void append_number(std::string &text, const std::uint32_t value, const std::uint32_t digits = 0)
{
	char buffer[10];
	const auto [end, error] = std::to_chars(buffer, buffer + sizeof(buffer), value);
	for (auto length = static_cast<std::uint32_t>(end - buffer); length < digits; ++length) {
		text += '0';
	}
	text.append(buffer, end);
}

// A header field: printable ASCII without spaces, at most max_size; "-" if empty
void append_field(std::string &text, const std::string_view field, const std::size_t max_size)
{
	if (field.empty()) {
		text += NIL;
		return;
	}
	const auto length = field.size() < max_size ? field.size() : max_size;
	for (std::size_t i = 0; i < length; ++i) {
		const char c = field[i];
		text += c > ' ' && c <= '~' ? c : '_';
	}
}

// 2026-12-07T01:21:10.839Z
void append_timestamp(std::string &text, const Timestamp &time)
{
	append_number(text, time.year, 4);
	text += '-';
	append_number(text, time.month, 2);
	text += '-';
	append_number(text, time.day, 2);
	text += 'T';
	append_number(text, time.hour, 2);
	text += ':';
	append_number(text, time.minute, 2);
	text += ':';
	append_number(text, time.second, 2);
	text += '.';
	append_number(text, time.millisecond, 3);
	text += 'Z';
}

} // namespace syslog::message::detail

namespace syslog::message {

std::string format(const Header &header, const std::string_view message, const std::uint32_t max_size)
{
	namespace detail = syslog::message::detail;
	std::string text = "<";
	detail::append_number(text, static_cast<std::uint32_t>(header.facility) * 8 + static_cast<std::uint32_t>(header.severity));
	text += '>';
	text += detail::VERSION;
	text += ' ';
	if (header.timestamp) {
		detail::append_timestamp(text, *header.timestamp);
	} else {
		text += detail::NIL;
	}
	text += ' ';
	detail::append_field(text, header.hostname, detail::MAX_HOSTNAME);
	text += ' ';
	detail::append_field(text, header.app_name, detail::MAX_APP_NAME);
	text += ' ';
	if (header.process) {
		detail::append_number(text, *header.process);
	} else {
		text += detail::NIL;
	}
	text += ' ';
	detail::append_field(text, header.message_id, detail::MAX_MESSAGE_ID);
	text += " - ";	// no structured data
	if (text.size() < max_size) {
		const auto room = max_size - text.size();
		text.append(message.substr(0, room));
	}
	return text;
}

std::size_t piece_length(const std::string_view text, const std::size_t room)
{
	if (text.size() <= room) {
		return text.size();
	}
	auto length = room;
	while (length > 0 && (static_cast<unsigned char>(text[length]) & 0xC0) == 0x80) {
		length--;
	}
	return length > 0 ? length : room;
}

} // namespace syslog::message
