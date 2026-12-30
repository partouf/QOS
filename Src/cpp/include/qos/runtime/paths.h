#pragma once
// Paths for user programs: what a path a person gives ("motd.txt",
// "../etc/hosts", "/bin/ls") is as the module fs takes it (from the root,
// without a leading '/': "etc/motd.txt"). A relative path is taken from
// the working directory, the environment group's (module userenv,
// qos::runtime::userenv_group()), which the program shares with its
// starter and the programs it starts. In Src/user/runtime/paths.cpp.
//
//   const auto path = qos::runtime::paths::fs_path("../etc/hosts");	// in /bin: "etc/hosts"

#include "qos/modules/fs.h"

#include <cstdint>
#include <expected>
#include <string>
#include <string_view>

namespace qos::runtime::paths {

// The working directory ("/", "/etc"); "/" if the program has no group
std::string working_directory();

// path as fs takes it: a relative one from the working directory, "." and
// ".." worked out ("a/./b/../c" is "a/c"; ".." of the root is the root),
// without leading, trailing or doubled '/'s ("/etc/" is "etc", the root "")
std::string fs_path(std::string_view path);

// fs::access(path, wanted), path as fs takes it; where the module fs hasn't it
// yet, by what fs::status says
fs::AccessResult access(std::string_view path, std::uint32_t wanted);

// Why change_working_directory() didn't
enum class DirectoryError {
	NOT_FOUND,		// nothing at that path (or the path is empty)
	NOT_A_DIRECTORY,	// a file
	NOT_ALLOWED,		// not the program's to go through
	TOO_LONG,		// longer than userenv::MAX_CWD
	NO_GROUP,		// the program has no environment group
};

// The working directory path from now on (for the programs of the group
// too), if it is a directory
[[nodiscard]] std::expected<void, DirectoryError> change_working_directory(std::string_view path);

// What error means, for a message ("not a directory")
std::string_view describe(DirectoryError error);

} // namespace qos::runtime::paths
