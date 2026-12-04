#pragma once

// Paths inside an image: "name" (the root) or "directory/name", with or
// without a leading '/'. One level of directories.

#include <cstddef>
#include <string>
#include <string_view>

namespace qosfs {

struct Path {
	std::string directory;	// "" = the root
	std::string name;

	std::string text() const;
};

// Throws Error for an empty name or more than one level.
Path parse_path(std::string_view text);

// The text without leading and trailing '/'.
std::string_view trim_slashes(std::string_view text);

// Throws Error unless the name fits a record: not empty, at most `length`
// characters, no '/' or zero byte. `what` names it in the message ("file").
void check_name(std::string_view name, std::size_t length, std::string_view what);

// "/" for the root, otherwise the name.
std::string_view directory_text(std::string_view directory);

} // namespace qosfs
