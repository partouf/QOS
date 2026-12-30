#pragma once
// Who logs in over SSH: not sbin/sshd's word, which any program could give,
// but the signature of the user's own key, checked here against the keys in
// /users/NAME.pub (which only sudod writes). Each connection's signature
// counts once.
#include "protocol.h"

#include <cstdint>
#include <expected>
#include <string>

namespace sudod::ssh_logins {

// The user's name, or why not
std::expected<std::string, std::string> proven_user(std::uint32_t caller, const sudo::protocol::SshLogin &login);

} // namespace sudod::ssh_logins
