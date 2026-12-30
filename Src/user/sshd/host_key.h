// The server's host key
#pragma once

#include <libssh/libssh.h>

#include <string_view>

namespace sshd::host_key {

// The Ed25519 host key in path (OpenSSH's private key format). Without one
// there, sbin/sudod makes it (sudod's host_key.h); if it can't, one for this
// run only. nullptr if none could be made.
ssh_key load_or_make(std::string_view path);

} // namespace sshd::host_key
