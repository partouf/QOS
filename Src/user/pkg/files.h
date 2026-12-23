#pragma once

// Files as pkg uses them, through the module fs (paths from the root, as
// "data/var/pkg/..."): whole small files, directories made and removed,
// directory listings

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pkg::files {

// The whole file; nullopt if there is none or it can't be read
std::optional<std::string> read_whole(std::string_view path);

// The file made anew with text: written to path.new first, then renamed
// over path, so a cut leaves the old file or the new one
bool write_whole(std::string_view path, std::string_view text);

// path and every directory above it made where missing
bool make_directories(std::string_view path);

// The directory of path ("a/b/c": "a/b"; "c": "")
std::string_view directory_of(std::string_view path);

// The names in a directory (files and directories); empty if there is none
std::vector<std::string> names_in(std::string_view directory);

// Whether path is a directory
bool is_directory(std::string_view path);

// Directories from path up to (not including) stop removed while empty
void remove_empty_directories(std::string_view path, std::string_view stop);

// A directory and everything in it removed; false if something stayed
bool remove_tree(std::string_view path);

} // namespace pkg::files
