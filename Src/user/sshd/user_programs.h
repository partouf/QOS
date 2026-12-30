#pragma once
// What a client runs, as the user it logged in as: sbin/sudod starts it
// (SSH_LOGIN, Src/user/sudod/protocol.h), for this program may not
#include "relay.h"

#include "../sudod/protocol.h"

#include "qos/modules/channels.h"

#include <cstdint>
#include <optional>
#include <string>

namespace sshd::user_programs {

struct Window {
	std::string kind;	// what the client calls its terminal: "xterm-256color"
	channels::Size size;
	bool has_changed;	// its size, since the program was last told
};

// Until it ends, what the client sends is its input, and what it writes goes
// to the client; on a terminal of its own for the user's shell with a window
// (whose changes the client's callbacks learn meanwhile). If the client
// leaves before that, sudod ends it. Its exit status, 127 if it couldn't be
// started (the client is told why).
std::uint32_t run(relay::Client &client, sudo::protocol::SshLogin login, std::optional<Window> &window);

} // namespace sshd::user_programs
