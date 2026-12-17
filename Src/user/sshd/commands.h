// A client's command (ssh HOST COMMAND), carried out by bin/sh
#pragma once

#include "relay.h"

#include <cstdint>
#include <string>

namespace sshd::commands {

// command run by "sh -c" (empty: by sh, which reads commands from the client)
// in the root, with an environment of its own; until
// it ends, what the client sends is its standard input and what it writes
// goes to the client, each at once. If the client leaves before that, it is
// ended, with what it started. Its exit status, 127 if it couldn't be
// started (the client is told).
std::uint32_t run(relay::Client &client, const std::string &command);

} // namespace sshd::commands
