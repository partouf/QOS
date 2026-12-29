#pragma once
// A password as it is stored: Argon2id, in the text form other systems use
// too ("$argon2id$v=19$m=19456,t=2,p=1$SALT$HASH")
#include <optional>
#include <string>
#include <string_view>

namespace passwd::password_hash {

constexpr std::string_view START = "$argon2id$";

// With a salt of its own; nothing without randomness or memory
std::optional<std::string> make(std::string_view password);

} // namespace passwd::password_hash
