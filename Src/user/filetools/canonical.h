#pragma once
// Whether two paths are the same file: the one path each file has
#include <string>
#include <string_view>

namespace filetools {

// path (as fs takes it) with every link on it followed, also at its end,
// and the names as their directories have them (FAT finds them in any case).
// From where nothing is there on, as given; path itself if its links go round.
std::string canonical(std::string_view path);

} // namespace filetools
