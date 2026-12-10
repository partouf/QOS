// Who may log in: public keys in OpenSSH's authorized_keys format
#pragma once

#include <libssh/libssh.h>

#include <string_view>

namespace sshd::authorized_keys {

// Whether key is one of the keys in the file at path: a line each, "TYPE
// BASE64 [COMMENT]" ("ssh-ed25519 AAAA... me@host"); empty lines and lines
// starting with '#' don't count, and neither do options in front of the
// type. False if the file isn't there.
bool contains(std::string_view path, ssh_key key);

} // namespace sshd::authorized_keys
