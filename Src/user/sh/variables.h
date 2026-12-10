// The variables the shell replaces in a command line ($NAME, sh::words)
#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace sh::variables {

// The value of name: ? the last command's status (status.h: a program's
// exit code asked for now); PWD the working directory (getcwd, always as it
// is now, also after a program changed it); any other name the
// environment variable (getenv: the environment group's, keys
// case-insensitive), empty if it isn't set
std::optional<std::string> lookup(std::string_view name);

} // namespace sh::variables
