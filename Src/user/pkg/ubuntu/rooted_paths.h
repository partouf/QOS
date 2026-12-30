#pragma once

// Paths in Ubuntu's root (/data/linux), from that root, without a leading
// '/'. Ubuntu's /bin, /sbin, /lib and /lib64 are links to those in /usr:
// here everything is put under usr/ itself. Pure.

#include <optional>
#include <string>
#include <string_view>

namespace pkg::ubuntu::paths {

// An archive's path ("./lib/x"): "usr/lib/x"; nullopt if it isn't one
// inside the root ("..", an empty part)
std::optional<std::string> from_root(std::string_view path);

// The target for the link at `link` (from_root's): relative, so it is
// right from QOS's root and from Ubuntu's; nullopt if it leads out of the root
std::optional<std::string> link_target(std::string_view link, std::string_view target);

} // namespace pkg::ubuntu::paths
