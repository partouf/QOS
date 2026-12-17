// An interactive login (ssh HOST): bin/sh on a terminal for the client's
// window (channels::open_remote)
#pragma once

#include "relay.h"

#include "qos/modules/channels.h"

#include <cstdint>
#include <string>

namespace sshd::logins {

struct Window {
	std::string kind;	// what the client calls its terminal: "xterm-256color"
	channels::Size size;
	bool has_changed;	// its size, since the program was last told
};

// sh, in the root, with an environment of its own, until it ends or the
// client leaves, which ends it and what it started. Its exit status, 127 if
// it couldn't be started (the client is told). window changes meanwhile, as
// the client's callbacks learn it.
std::uint32_t run(relay::Client &client, Window &window);

} // namespace sshd::logins
