// The server's host key
#pragma once

#include <libssh/libssh.h>

#include <string_view>

namespace sshd::host_key {

// The Ed25519 host key in path (OpenSSH's private key format); without
// one there, a new one, saved there for the next start (if that fails it
// is used anyway, and the next start makes another). nullptr if none
// could be made.
ssh_key load_or_make(std::string_view path);

} // namespace sshd::host_key
