#pragma once
// Paths of libposix as the module fs takes them (paths.cpp)

#include <string>
#include <string_view>

namespace qos::posix::paths {

// The working directory: the environment group's (module userenv,
// qos::runtime::userenv_group()), shared with the program's starter and
// the programs it starts; "/" if the program has no group
std::string working_directory();

// A POSIX path as fs takes it: a relative one from the working directory,
// "." and ".." worked out ("a/./b/../c" is "a/c"; ".." of the root is the
// root), without leading, trailing or doubled '/'s ("/etc/" is "etc", the
// root ""). The first call mounts the layers every POSIX program gets
// (Docs/FsLayers.md): tmp in memory, proc (the program: proc/self/exe),
// dev (devices: null, zero, urandom, random).
std::string fs_path(std::string_view path);

// Links followed at most this often for one path (then ELOOP)
constexpr int MAX_LINKS = 8;

// A path as fs takes it with the link it names followed, as open and stat
// do: while it is a link, its target (from the root, as fs takes it) in
// its place; false after MAX_LINKS. Only the whole path is followed: links
// lead to files (proc/self/exe), none sits in the middle of a path.
bool follow(std::string_view path, std::string &followed);

} // namespace qos::posix::paths
