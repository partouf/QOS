// One client's connection, from the key exchange to its end
#pragma once

#include <libssh/libssh.h>

#include <string_view>

namespace sshd::sessions {

// Serve session (accepted, its key exchange not done yet) until the client
// leaves: login by public key only (a key in the file at allowed_keys,
// sshd::authorized_keys), then one session channel; its "exec" request is
// carried out by bin/sh (sshd::commands) and answered with the output and
// exit status. libssh's server callbacks note what the client asks for,
// the loop here acts on it between polls; a client quiet for 5 minutes is
// let go. A "shell" request (an interactive login) is refused with a
// message: QOS has no pseudo-terminals yet. One line per command on the
// standard output.
void serve(ssh_session session, std::string_view allowed_keys);

} // namespace sshd::sessions
