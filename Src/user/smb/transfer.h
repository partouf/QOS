#pragma once
// smb get and smb put

#include "connection.h"

#include <cstdint>
#include <expected>
#include <string>

namespace smb {

// A file of the share as the file local here (made, or emptied first), or
// the other way round; "-" for local is the standard output or input: the
// bytes copied, or why it failed. What did arrive stays.
std::expected<std::uint64_t, std::string> get(const Connection &connection, const std::string &path, const std::string &local);
std::expected<std::uint64_t, std::string> put(const Connection &connection, const std::string &local, const std::string &path);

} // namespace smb
