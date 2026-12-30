#pragma once
#include <cstddef>
#include <optional>
#include <string>

namespace sudokey::new_passphrase {

constexpr std::size_t SHORTEST = 10;

// A passphrase someone chooses, typed twice; nothing (and why said) if the
// two differ or it is too short. left_over: sudo::passphrase::ask's
std::optional<std::string> ask(std::string &left_over);

} // namespace sudokey::new_passphrase
