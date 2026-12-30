#pragma once
// Asking sbin/sudod for a change to a user (protocol.h), for bin/passwd and
// sbin/sudokey
#include "protocol.h"

#include <optional>
#include <string>
#include <vector>

namespace sudod::client {

// Waits for the answer: nothing if it is done, else why not
std::optional<std::string> ask(sudo::protocol::Kind kind, const std::vector<std::string> &words);

} // namespace sudod::client
