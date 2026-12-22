#pragma once
// etc/sudo_allow: which public keys may grant which group. One line per key,
// the group (2 .. 9), then the key as in OpenSSH's authorized_keys
// ("3 ssh-ed25519 AAAA... comment"); '#' starts a comment line. Used only
// while the file itself is of group 2 or lower, so that only a daemon can
// have put a key there.
#include <libssh/libssh.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace sudod::allowed_keys {

struct Allowance {
	std::uint32_t group;	// the most privileged group the key may grant
	std::string comment;
};

// key's line in the file at path, if the file may be used and lists it;
// else nullopt and why (for the log and the caller)
std::optional<Allowance> find(std::string_view path, ssh_key key, std::string &why);

} // namespace sudod::allowed_keys
