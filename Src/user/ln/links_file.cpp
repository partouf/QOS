// The text of fs::LINKS_FILE (links_file.h)
#include "links_file.h"

#include <string>
#include <string_view>
#include <vector>

namespace ln::links_file::detail {

// The words of a line before its comment: the link's path and its target,
// without leading or trailing '/'s (either empty if the line has none)
struct Words {
	std::string_view path;
	std::string_view target;
};

std::string_view trimmed(std::string_view path)
{
	while (path.starts_with('/')) {
		path.remove_prefix(1);
	}
	while (path.ends_with('/')) {
		path.remove_suffix(1);
	}
	return path;
}

// The next word of rest, which keeps what follows it
std::string_view next_word(std::string_view &rest)
{
	constexpr std::string_view SPACE = " \t\r";
	const auto start = rest.find_first_not_of(SPACE);
	if (start == std::string_view::npos) {
		rest = {};
		return {};
	}
	rest.remove_prefix(start);
	const auto end = rest.find_first_of(SPACE);
	const auto word = rest.substr(0, end);
	rest.remove_prefix(end == std::string_view::npos ? rest.size() : end);
	return word;
}

Words words_of(std::string_view line)
{
	line = line.substr(0, line.find('#'));
	const auto path = next_word(line);
	const auto target = next_word(line);
	return Words{trimmed(path), trimmed(target)};
}

// Each line of text (without its '\n') to visit, in order
template <typename Visit>
void each_line(std::string_view text, Visit visit)
{
	while (!text.empty()) {
		const auto end = text.find('\n');
		visit(text.substr(0, end));
		text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
	}
}

} // namespace ln::links_file::detail

namespace ln::links_file {

std::vector<Link> links_in(const std::string_view text)
{
	std::vector<Link> links;
	detail::each_line(text, [&links](const std::string_view line) {
		const auto words = detail::words_of(line);
		if (!words.path.empty()) {
			links.push_back(Link{std::string{words.path}, std::string{words.target}});
		}
	});
	return links;
}

bool has_link(const std::string_view text, const std::string_view path)
{
	bool found = false;
	detail::each_line(text, [&found, path](const std::string_view line) {
		found = found || detail::words_of(line).path == path;
	});
	return found;
}

std::string without_link(const std::string_view text, const std::string_view path)
{
	std::string kept;
	detail::each_line(text, [&kept, path](const std::string_view line) {
		if (detail::words_of(line).path != path) {
			kept += line;
			kept += '\n';
		}
	});
	return kept;
}

std::string with_link(const std::string_view text, const std::string_view path, const std::string_view target)
{
	std::string added{text};
	if (!added.empty() && !added.ends_with('\n')) {
		added += '\n';
	}
	added += path;
	added += ' ';
	added += target;
	added += '\n';
	return added;
}

} // namespace ln::links_file
