#pragma once
// Who to be on the server

#include <optional>
#include <string>

namespace smb {

struct Credentials {
	std::string user;	// "": nobody in particular (a guest)
	std::string domain;
	std::string password;
};

// From a file as smbclient's -A and mount.cifs take it, one "username =
// NAME", "password = WORD" or "domain = NAME" a line; nullopt (errno set)
// if it can't be read
std::optional<Credentials> read_credentials(const std::string &path);

// Typed at the terminal, not shown; nullopt if the standard input isn't one
// or gives nothing
std::optional<std::string> ask_password(const std::string &user);

} // namespace smb
