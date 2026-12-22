// sbin/update's requests (see protocol.h)
#include "protocol.h"

#include <charconv>

namespace update::protocol {

std::string request_header(const std::string_view target, const std::uint32_t size)
{
	return "install " + std::string{target} + " " + std::to_string(size) + "\n";
}

std::optional<Header> header_of(const std::string_view received, bool &is_bad)
{
	is_bad = false;
	const auto end = received.find('\n');
	if (end == std::string_view::npos) {
		is_bad = received.size() > 256;	// no line is that long: not a request
		return std::nullopt;
	}
	const auto line = received.substr(0, end);
	constexpr std::string_view INSTALL = "install ";
	const auto space = line.rfind(' ');
	if (!line.starts_with(INSTALL) || space < INSTALL.size()) {
		is_bad = true;
		return std::nullopt;
	}
	Header header{std::string{line.substr(INSTALL.size(), space - INSTALL.size())}, 0, end + 1};
	const auto number = line.substr(space + 1);
	const auto [stop, error] = std::from_chars(number.data(), number.data() + number.size(), header.size);
	if (error != std::errc{} || stop != number.data() + number.size() || header.size > MAX_FILE) {
		is_bad = true;
		return std::nullopt;
	}
	return header;
}

} // namespace update::protocol
