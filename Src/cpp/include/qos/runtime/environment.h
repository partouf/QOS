#pragma once
// The environment variables of user programs: the environment group's
// (module userenv, qos::runtime::userenv_group()), which the program
// shares with its starter and the programs it starts. Keys are
// case-insensitive, as the group has them ("Path" finds "PATH"). libposix's
// getenv and environ are the same variables, for POSIX code.
//
//   const auto path = qos::runtime::environment::variable("PATH");	// nullopt if not set

#include <optional>
#include <string>
#include <string_view>

namespace qos::runtime::environment {

// The value of variable name; nullopt if it isn't set (or the program has
// no group)
[[nodiscard]] std::optional<std::string> variable(std::string_view name);

} // namespace qos::runtime::environment
