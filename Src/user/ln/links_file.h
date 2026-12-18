#pragma once
// The text of fs::LINKS_FILE, for ln: a link a line, "PATH TARGET", both
// from the root; '#' starts a comment. Lines are kept as they are, except
// the ones of the link a change is about.
#include <string>
#include <string_view>
#include <vector>

namespace ln::links_file {

struct Link {
	std::string path;	// "etc/ssl"
	std::string target;	// "data/etc/ssl"
};

// The links in text, in its order
std::vector<Link> links_in(std::string_view text);

// Whether text has a line for the link at path
bool has_link(std::string_view text, std::string_view path);

// text without the lines of the link at path
std::string without_link(std::string_view text, std::string_view path);

// text with a line for the link at path added at its end
std::string with_link(std::string_view text, std::string_view path, std::string_view target);

} // namespace ln::links_file
