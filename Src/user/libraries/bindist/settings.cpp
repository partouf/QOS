// The settings file (see settings.h)
#include "bindist/settings.h"

#include <algorithm>

namespace bindist::detail {

bool is_blank(const char c)
{
	return c == ' ' || c == '\t' || c == '\r';
}

std::string_view trimmed(std::string_view text)
{
	while (!text.empty() && is_blank(text.front())) {
		text.remove_prefix(1);
	}
	while (!text.empty() && is_blank(text.back())) {
		text.remove_suffix(1);
	}
	return text;
}

} // namespace bindist::detail

namespace bindist {

std::string_view Settings::value_of(const std::string_view word) const
{
	const auto found = std::ranges::find(other, word, &std::pair<std::string, std::string>::first);
	return found == other.end() ? std::string_view{} : std::string_view{found->second};
}

Result<Settings> parse_settings(const std::string_view text)
{
	Settings settings;
	std::size_t number = 0;
	for (std::size_t at = 0; at < text.size();) {
		const auto end = std::min(text.find('\n', at), text.size());
		auto line = text.substr(at, end - at);
		at = end + 1;
		++number;
		if (const auto comment = line.find('#'); comment != std::string_view::npos) {
			line = line.substr(0, comment);
		}
		line = detail::trimmed(line);
		if (line.empty()) {
			continue;
		}
		const auto blank = std::ranges::find_if(line, detail::is_blank) - line.begin();
		const auto word = line.substr(0, static_cast<std::size_t>(blank));
		const auto value = detail::trimmed(line.substr(static_cast<std::size_t>(blank)));
		if (value.empty()) {
			return std::unexpected(Error{ErrorKind::SETTINGS,
				"line " + std::to_string(number) + ": \"" + std::string{word} + "\" without a value"});
		}
		if (word == "url") {
			settings.url = value;
			while (settings.url.ends_with('/')) {
				settings.url.pop_back();
			}
		} else if (word == "key") {
			settings.key = value;
		} else if (word == "channel") {
			settings.channel = value;
		} else if (word == "ca") {
			settings.ca_file = value;
		} else {
			settings.other.emplace_back(std::string{word}, std::string{value});
		}
	}
	if (settings.url.empty()) {
		return std::unexpected(Error{ErrorKind::SETTINGS, "no url"});
	}
	if (settings.key.empty()) {
		return std::unexpected(Error{ErrorKind::SETTINGS, "no key"});
	}
	return settings;
}

} // namespace bindist
