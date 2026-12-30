#include "mounts_file.h"

#include <string>
#include <string_view>

namespace mounts_file::detail {

std::string_view first_word(const std::string_view line)
{
	const auto start = line.find_first_not_of(" \t");
	if (start == std::string_view::npos || line[start] == '#') {
		return {};
	}
	return line.substr(start, line.find_first_of(" \t\r#", start) - start);
}

// name's lines taken out, replacement (if not empty) in the first one's place
std::string changed(std::string_view text, const std::string_view name, const std::string_view replacement)
{
	std::string result;
	bool is_placed = replacement.empty();
	while (!text.empty()) {
		const auto end = text.find('\n');
		const auto line = text.substr(0, end);
		text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
		if (first_word(line) != name) {
			result.append(line).append("\n");
		} else if (!is_placed) {
			result.append(replacement).append("\n");
			is_placed = true;
		}
	}
	if (!is_placed) {
		result.append(replacement).append("\n");
	}
	return result;
}

} // namespace mounts_file::detail

namespace mounts_file {

bool has(std::string_view text, const std::string_view name)
{
	while (!text.empty()) {
		const auto end = text.find('\n');
		if (detail::first_word(text.substr(0, end)) == name) {
			return true;
		}
		text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
	}
	return false;
}

std::string with(const std::string_view text, const std::string_view name, const std::string_view partition)
{
	return detail::changed(text, name, std::string{name} + ' ' + std::string{partition});
}

std::string without(const std::string_view text, const std::string_view name)
{
	return detail::changed(text, name, {});
}

} // namespace mounts_file
