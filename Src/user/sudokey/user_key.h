#pragma once
// A user's own key, /users/NAME.key, which sbin/sudod writes:
//   sudokey -u NAME [-n]          makes it, with a passphrase typed twice; one
//                                 that is there: its passphrase changed, or
//                                 with -n a new key instead (the passphrase
//                                 forgotten). For NAME itself, who gives its
//                                 password, or through sudo
//   sudokey --allow NAME CLEARANCE|none   what sudo grants for it: needs
//                                 clearance 3 (sudo -k /etc/sudo_key sudokey ...:
//                                 without -k sudo takes your own key, allowed or not)
//   sudokey --put NAME TEXT       what the first has sudo run
#include "qos/runtime/program.h"

#include <optional>

namespace sudokey::user_key {

// The exit code; nothing if the arguments are none of these
std::optional<int> run(const qos::runtime::Arguments &arguments);

} // namespace sudokey::user_key
