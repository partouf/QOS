#include "homes.h"

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>

namespace userenv::home_places {

bool is_place(const std::string_view path)
{
	return path.size() > 1 && path.starts_with('/') && !path.ends_with('/')
		&& std::ranges::none_of(path, [](const char c) { return c == ':' || c == '#' || static_cast<unsigned char>(c) < ' ' || c == '\x7F'; });
}

std::string place_in(std::string_view text)
{
	constexpr std::string_view BLANKS = " \t\r";
	while (!text.empty()) {
		const auto end = std::min(text.find('\n'), text.size());
		auto line = text.substr(0, end);
		text.remove_prefix(std::min(end + 1, text.size()));
		line = line.substr(0, line.find('#'));
		const auto first = line.find_first_not_of(BLANKS);
		if (first == std::string_view::npos) {
			continue;
		}
		line = line.substr(first, line.find_last_not_of(BLANKS) + 1 - first);
		return std::string{is_place(line) ? line : DEFAULT};
	}
	return std::string{DEFAULT};
}

std::string text_for(const std::string_view place)
{
	return "# Where new users' homes are made (useradd -D -b DIRECTORY)\n" + std::string{place} + '\n';
}

} // namespace userenv::home_places
