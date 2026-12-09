#pragma once
// Paths of libposix as the module fs takes them (paths.cpp)

#include <string>
#include <string_view>

namespace qos::posix::paths {

// A POSIX path as fs takes it: without its leading '/'s ("/etc/x" is
// "etc/x"; there is no working directory) and its trailing ones ("etc/"
// is "etc"). The first call mounts the
// layers every POSIX program gets (Docs/FsLayers.md): tmp in memory, proc
// (the program: proc/self/exe), dev (devices: null, zero, urandom, random).
std::string_view fs_path(std::string_view path);

// Links followed at most this often for one path (then ELOOP)
constexpr int MAX_LINKS = 8;

// A path as fs takes it with the link it names followed, as open and stat
// do: while it is a link, its target (as fs takes it) in its place; false
// after MAX_LINKS. Only the whole path is followed: links lead to files
// (proc/self/exe), none sits in the middle of a path.
bool follow(std::string_view path, std::string &followed);

} // namespace qos::posix::paths
