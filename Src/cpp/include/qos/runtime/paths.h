#pragma once
// Paths for user programs: what a path a person gives ("motd.txt",
// "../etc/hosts", "/bin/ls") is as the module fs takes it (from the root,
// without a leading '/': "etc/motd.txt"). A relative path is taken from
// the working directory, the environment group's (module userenv,
// qos::runtime::userenv_group()), which the program shares with its
// starter and the programs it starts. In Src/user/runtime/paths.cpp; the
// runtime's streams (qos::runtime::stream::File) and <filesystem> use it,
// and so does libposix.
//
//   const auto path = qos::runtime::paths::fs_path("../etc/hosts");	// in /bin: "etc/hosts"

#include <string>
#include <string_view>

namespace qos::runtime::paths {

// The working directory ("/", "/etc"); "/" if the program has no group
std::string working_directory();

// path as fs takes it: a relative one from the working directory, "." and
// ".." worked out ("a/./b/../c" is "a/c"; ".." of the root is the root),
// without leading, trailing or doubled '/'s ("/etc/" is "etc", the root "")
std::string fs_path(std::string_view path);

} // namespace qos::runtime::paths
