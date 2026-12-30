#pragma once
// A password as it is stored: Argon2id, in the text form other systems use
// too ("$argon2id$v=19$m=19456,t=2,p=1$SALT$HASH")
#include <optional>
#include <string>
#include <string_view>

namespace accounts::password_hash {

constexpr std::string_view START = "$argon2id$";

// With a salt of its own; nothing without randomness or memory
std::optional<std::string> make(std::string_view password);

// Whether password is the one stored was made of; false for anything that
// isn't such a text ("x": no password)
bool fits(std::string_view password, std::string_view stored);

// A text as make()'s that no password is known for: to take as long over a
// user that isn't there
std::string_view nobodys();

} // namespace accounts::password_hash
