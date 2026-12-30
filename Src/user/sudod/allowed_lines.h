#pragma once
// The lines of etc/sudo_allow that belong to a user: their comment is
// "user:NAME" (a name holds no ':', so no other comment is taken for one).
// Only texts: tools/tests/sudod_test.cpp.
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace sudod::allowed_lines {

// What the user's line grants; nothing without one
std::optional<std::uint32_t> granted_to(std::string_view text, std::string_view name);

// Whether the user's line has this key ("ssh-ed25519 AAAA...")
bool has_key(std::string_view text, std::string_view name, std::string_view key);

std::string without(std::string_view text, std::string_view name);

// The user's line replaced, or added
std::string with(std::string_view text, std::string_view name, std::uint32_t clearance, std::string_view key);

} // namespace sudod::allowed_lines
