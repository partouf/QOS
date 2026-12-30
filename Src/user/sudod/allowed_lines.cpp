#include "allowed_lines.h"

#include <algorithm>
#include <cstddef>

namespace sudod::allowed_lines::detail {

std::string_view take_line(std::string_view &text)
{
	const auto end = std::min(text.find('\n'), text.size());
	const auto line = text.substr(0, end);
	text.remove_prefix(std::min(end + 1, text.size()));
	return line;
}

bool is_users(std::string_view line, const std::string_view name)
{
	while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
		line.remove_suffix(1);
	}
	return !line.starts_with('#') && line.ends_with(" user:" + std::string{name});
}

std::optional<std::string_view> line_of(std::string_view text, const std::string_view name)
{
	while (!text.empty()) {
		if (const auto line = take_line(text); is_users(line, name)) {
			return line;
		}
	}
	return std::nullopt;
}

} // namespace sudod::allowed_lines::detail

namespace sudod::allowed_lines {

std::optional<std::uint32_t> granted_to(const std::string_view text, const std::string_view name)
{
	const auto line = detail::line_of(text, name);
	if (!line || line->size() < 2 || (*line)[0] < '0' || (*line)[0] > '9' || (*line)[1] != ' ') {
		return std::nullopt;
	}
	return static_cast<std::uint32_t>((*line)[0] - '0');
}

bool has_key(const std::string_view text, const std::string_view name, const std::string_view key)
{
	const auto line = detail::line_of(text, name);
	return line && line->contains(" " + std::string{key} + " ");
}

std::string without(std::string_view text, const std::string_view name)
{
	std::string kept;
	while (!text.empty()) {
		if (const auto line = detail::take_line(text); !detail::is_users(line, name)) {
			kept += line;
			kept += '\n';
		}
	}
	return kept;
}

std::string with(const std::string_view text, const std::string_view name, const std::uint32_t clearance, const std::string_view key)
{
	return without(text, name) + std::to_string(clearance) + ' ' + std::string{key} + " user:" + std::string{name} + '\n';
}

} // namespace sudod::allowed_lines
