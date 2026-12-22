#pragma once
// Passphrases from the standard input: on a terminal typed without echo
// (raw mode, Backspace kept), else one line of what comes (a file, a pipe:
// for scripts and tests). Shared by sbin/sudo and sbin/sudokey.
#include <optional>
#include <string>
#include <string_view>

namespace sudo::passphrase {

// Whether the standard input is a terminal
bool is_terminal();

// One passphrase: typed on the terminal, without echo, after prompt on the
// error stream; or a line of the input that isn't a terminal (given by a
// program or a file: no prompt, nobody types it); nullopt at the end of
// the input or on Ctrl+C. Of a non-terminal input, what was read past the
// line stays in left_over (and is read from there first).
std::optional<std::string> ask(std::string_view prompt, std::string &left_over);

// Overwritten before it goes, so it doesn't stay in freed memory
void forget(std::string &passphrase);

} // namespace sudo::passphrase
