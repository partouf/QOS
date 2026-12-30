#pragma once
// Whether etc/passwd's text has anyone who can log in: a password, and
// neither uid nor default gid 0 (userenv::login_clearance)
#include <string_view>

namespace sudod::passwd_lines {

bool has_login(std::string_view text);

} // namespace sudod::passwd_lines
