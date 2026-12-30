#pragma once
// What useradd, groupadd and passwd share: userenv's answers in words, and
// numbers and groups as they are typed.
#include "qos/modules/userenv.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace accounts {

constexpr int DONE = 0;
constexpr int FAILED = 1;
constexpr int WRONG_ARGUMENTS = 2;

// "PROGRAM: what: why" on the standard error
void report(std::string_view program, std::string_view what, std::string_view why);

std::string describe(userenv::AccountChange change);

// Whether change is DONE; else reported
bool is_done(std::string_view program, std::string_view what, userenv::AccountChange change);

std::optional<std::uint32_t> id_in(std::string_view text);

// The gid of a group given by its name or gid; nothing if there is none
std::optional<std::uint32_t> group_in(std::string_view text);

// Whether the user has one (a hash of bin/passwd's)
bool has_password(std::uint32_t uid);

// name, full name, ... of a user (userenv::user_text)
std::string text_of(std::uint32_t uid, userenv::UserText which);

} // namespace accounts
