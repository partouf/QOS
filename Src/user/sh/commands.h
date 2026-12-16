// Carrying out one command: a builtin, or a program run until it ends
#pragma once

#include "builtins.h"
#include "words.h"

#include <cstdint>
#include <optional>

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

// Carry out a line's commands (sh::words::split_list) one after another:
// each is split into words (sh::words::split, $NAME replaced by
// sh::variables) only when its turn comes, so it sees what the ones before
// it did; after "&&" only if the last status ($?) is 0, after "||" only if
// it isn't. Each may be a pipeline ("a | b", programs at the same time,
// the last one's status), have its streams redirected ("> FILE") and be
// timed ("time a | b": sh::timing); one
// that can't be taken apart gets status USAGE.
// The exit code if the builtin exit ended the shell, else nullopt.
std::optional<std::uint32_t> execute_list(std::span<const words::ListedCommand> commands);

} // namespace sh::commands
