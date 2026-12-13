#pragma once
// Small text files and copying text out (names.cpp, host_name.cpp)

#include <cstddef>
#include <string>
#include <string_view>

namespace qos::posix::text_files {

// A whole (small) file, empty if it can't be read
std::string whole(const char *path);

// Text into out ('\0'-terminated); false if it doesn't fit
bool copy(std::string_view text, char *out, std::size_t size);

} // namespace qos::posix::text_files
