#pragma once
// Directories and links copied, for cp -r; what isn't copied is said, and
// the rest goes on
#include <functional>
#include <string_view>

namespace cp::tree {

using CopyFile = std::function<bool(std::string_view from, std::string_view to)>;

// from's directory with everything in it to to (made if it isn't there),
// files by copy_file; false if something wasn't copied
bool copy_directory(std::string_view from, std::string_view to, const CopyFile &copy_file);

// A link at to with the target from has, as written; one there is replaced
bool copy_link(std::string_view from, std::string_view to);

} // namespace cp::tree
