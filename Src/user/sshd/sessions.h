// One client's connection, from the key exchange to its end
#pragma once

#include <libssh/libssh.h>

#include <string_view>

namespace sshd::sessions {

// Serve session (accepted, its key exchange not done yet) until the client
// leaves: login by public key only (a key in the file at allowed_keys,
// sshd::authorized_keys), then one session channel, for a command
// (sshd::commands), a login on a terminal (sshd::logins) or the subsystem
// "sftp" (scp and sftp, libssh's SFTP server on sshd's files). libssh's server
// callbacks note what the client asks for, the loop here acts on it. A
// client that doesn't log in within a minute, or then asks for nothing for
// 5, is let go. A line per command and login on the standard output.
// Called by a thread of its own for each client (sshd.cpp).
void serve(ssh_session session, std::string_view allowed_keys);

} // namespace sshd::sessions
