// One client's connection, from the key exchange to its end
#pragma once

#include <libssh/libssh.h>

namespace sshd::sessions {

// Serve session (accepted, its key exchange not done yet) until the client
// leaves: login by public key only (one in /users/NAME.pub), then one session
// channel, for a command, a shell or the subsystem "sftp" (scp and sftp), run
// as that user (sshd::user_programs). libssh's server callbacks note what the
// client asks for, the loop here acts on it. A client that doesn't log in
// within a minute, or then asks for nothing for 5, is let go. Lines per
// command and login on the standard output. Called by a thread of its own for
// each client (sshd.cpp).
void serve(ssh_session session);

} // namespace sshd::sessions
