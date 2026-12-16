#pragma once
// smb shares and smb ls

#include "connection.h"

#include <string>

namespace smb {

// The server's shares (connected to LISTING_SHARE), or what is in a
// directory, printed; false if it can't be had (connection.error())
bool list_shares(const Connection &connection);
bool list_directory(const Connection &connection, const std::string &path);

} // namespace smb
