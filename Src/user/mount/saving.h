#pragma once
// etc/mounts.conf (fs::MOUNTS_FILE) read and replaced, for mount --save and
// umount --save
#include <optional>
#include <string>
#include <string_view>

namespace saving {

// The file's text, empty if there is none; nothing if it can't be read
std::optional<std::string> mounts();

// text written into it, so it keeps its clearance
bool replace_mounts(std::string_view text);
// The same for any file
bool replace(std::string_view path, std::string_view text);

} // namespace saving
