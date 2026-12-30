#pragma once
// The text of etc/mounts.conf (fs::MOUNTS_FILE) changed, for mount --save
// and umount --save; its other lines, comments too, stay. Pure (host-tested,
// tools/tests/mounts_file_test.cpp).
#include <string>
#include <string_view>

namespace mounts_file {

// Whether a line is for NAME
bool has(std::string_view text, std::string_view name);

// The line "NAME PARTITION" in the place of NAME's, or at the end
std::string with(std::string_view text, std::string_view name, std::string_view partition);

// Without NAME's line
std::string without(std::string_view text, std::string_view name);

} // namespace mounts_file
