#pragma once
// A connection to one share, on libsmb2

#include "credentials.h"
#include "places.h"

// libsmb2's headers use these without including them
#include <stdint.h>
#include <time.h>
#include <smb2/smb2.h>
#include <smb2/libsmb2.h>

#include <string>
#include <string_view>

namespace smb {

// The share every server lists its shares through
constexpr std::string_view LISTING_SHARE = "IPC$";

class Connection {
public:
	Connection();
	~Connection();
	Connection(const Connection &) = delete;
	Connection &operator=(const Connection &) = delete;

	// Whether it is there now; else error() says why not. is_encrypted:
	// nothing unless the server encrypts (SMB 3)
	bool open(const std::string &server, std::string_view share, const Credentials &credentials, bool is_encrypted);
	smb2_context *context() const { return context_; }
	std::string error() const;

private:
	smb2_context *context_;
	bool is_open_ = false;
};

} // namespace smb
