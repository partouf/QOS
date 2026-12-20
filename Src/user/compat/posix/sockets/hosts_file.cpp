// The hosts file (see hosts_file.h)
#include "sockets/hosts_file.h"

#include <cstddef>
#include <optional>
#include <string_view>

namespace qos::posix::hosts_file::detail {

bool is_space(const char c)
{
	return c == ' ' || c == '\t';
}

char lower(const char c)
{
	return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

bool is_same_name(const std::string_view a, const std::string_view b)
{
	if (a.size() != b.size()) {
		return false;
	}
	for (std::size_t i = 0; i < a.size(); ++i) {
		if (lower(a[i]) != lower(b[i])) {
			return false;
		}
	}
	return true;
}

// The next word of rest, after spaces and tabs (rest keeps what follows)
std::string_view next_word(std::string_view &rest)
{
	while (!rest.empty() && is_space(rest.front())) {
		rest.remove_prefix(1);
	}
	std::size_t length = 0;
	while (length < rest.size() && !is_space(rest[length])) {
		++length;
	}
	const auto word = rest.substr(0, length);
	rest.remove_prefix(length);
	return word;
}

} // namespace qos::posix::hosts_file::detail

namespace qos::posix::hosts_file {

std::string_view next_line(std::string_view &rest)
{
	const auto end = rest.find('\n');
	auto line = rest.substr(0, end);
	rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
	if (!line.empty() && line.back() == '\r') {
		line.remove_suffix(1);
	}
	return line;
}

std::optional<Line> read_line(std::string_view line)
{
	namespace detail = qos::posix::hosts_file::detail;
	if (const auto comment = line.find('#'); comment != std::string_view::npos) {
		line = line.substr(0, comment);
	}
	auto rest = line;
	const auto address = address_text::parse_ipv4(detail::next_word(rest));
	const auto name = detail::next_word(rest);
	if (!address || name.empty()) {
		return std::nullopt;
	}
	while (!rest.empty() && (detail::is_space(rest.front()))) {
		rest.remove_prefix(1);
	}
	while (!rest.empty() && detail::is_space(rest.back())) {
		rest.remove_suffix(1);
	}
	return Line{.address = *address, .name = name, .aliases = rest};
}

bool has_name(const Line &line, const std::string_view name)
{
	namespace detail = qos::posix::hosts_file::detail;
	if (detail::is_same_name(line.name, name)) {
		return true;
	}
	for (auto rest = line.aliases;;) {
		const auto alias = detail::next_word(rest);
		if (alias.empty()) {
			return false;
		}
		if (detail::is_same_name(alias, name)) {
			return true;
		}
	}
}

} // namespace qos::posix::hosts_file
