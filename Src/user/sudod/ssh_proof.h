#pragma once
// What a client's key signs to log in over SSH (RFC 4252, section 7, and
// OpenSSH's publickey-hostbound-v00@openssh.com), taken apart
#include <optional>
#include <string>
#include <string_view>

namespace sudod::ssh_proof {

struct Proof {
	std::string connection;	// the session identifier: another one for each connection
	std::string name;	// who logs in
	std::string key;	// the public key's blob
};

std::optional<Proof> read(std::string_view signed_text);

} // namespace sudod::ssh_proof
