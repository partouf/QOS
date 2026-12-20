// The variables the shell replaces in a command line ($NAME, sh::words)
#pragma once

#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace sh::variables {

// The value of name: ? the last command's status (status.h: a program's
// exit code asked for now); PWD the working directory (getcwd, always as it
// is now, also after a program changed it); any other name the
// environment variable (getenv: the environment group's, keys
// case-insensitive), empty if it isn't set
// A script's: 0 its path, 1 .. 9 its arguments, # how many, * all of them
// with a space between, @ all of them with a '\0' between (each a word of
// its own, sh::words)
std::optional<std::string> lookup(std::string_view name);

// The script's path and arguments, for $0 .. $9, $#, $* and $@
void set_arguments(std::span<const std::string_view> path_and_arguments);

} // namespace sh::variables
