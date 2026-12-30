#pragma once
// The files of users that sudod keeps in /users (paths as fs takes them)
#include <cstddef>
#include <string>
#include <string_view>

namespace sudod::users_files {

constexpr std::string_view DIRECTORY = "users";
constexpr std::size_t MOST_NAME = 8;	// with ".key" or ".pub" a name on the QOS volume, at most 12 characters

std::string sudo_key(std::string_view name);	// the private key sudo signs with, encrypted
std::string ssh_keys(std::string_view name);	// the public keys it logs in with over SSH

// Whether the file is there and only programs of clearances 0 to 2 can have
// written it
bool is_ours(std::string_view path);

// text in NEW (the directory is made if it isn't there), then NEW in place of
// the file at path, if there is one
constexpr std::string_view NEW = "users/.new";
bool prepare(std::string_view text);
bool put_at(std::string_view path);

// text in a new file at path, of this program's clearance
bool write_new(std::string_view path, std::string_view text);

} // namespace sudod::users_files
