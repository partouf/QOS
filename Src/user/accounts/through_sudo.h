#pragma once
#include <span>
#include <string_view>

namespace accounts {

// This program once more, with these arguments, through sbin/sudo, which
// asks for its passphrase on the terminal: whether it exited with 0
bool through_sudo(std::string_view program, std::span<const std::string_view> arguments);

} // namespace accounts
