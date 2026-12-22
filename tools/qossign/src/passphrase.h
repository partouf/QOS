// Asking for the release key's passphrase
#pragma once

#include <optional>
#include <string>

namespace qossign::passphrase {

// A passphrase typed on the terminal without echo (prompt on it first), or
// the next line of the standard input when there is no terminal; nullopt
// if none was given
std::optional<std::string> ask(const std::string &prompt);

// Overwrite it before it goes
void forget(std::string &passphrase);

} // namespace qossign::passphrase
