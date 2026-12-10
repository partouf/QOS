// Carrying out one command: a builtin, or a program run until it ends
#pragma once

#include "builtins.h"

#include <span>
#include <string>

namespace sh::commands {

// Carry out the command words (the first one the builtin's or program's
// name, the rest its arguments; sh::words): a builtin (sh::builtins), or
// else a program, found as sh::programs::path says and run until it ends.
// What it did: EXIT only from the builtin exit; and its status, which is
// also $? from now on (sh::status): the builtin's, the program's exit
// code, NOT_FOUND or NOT_EXECUTABLE. No words: CONTINUE and $? unchanged.
builtins::Result execute(std::span<const std::string> words);

} // namespace sh::commands
