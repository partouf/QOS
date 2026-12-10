// A command line into words
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sh::words {

// The value of the variable called name; nullopt to leave "$name" as it
// was written
using Lookup = std::optional<std::string> (*)(std::string_view name);

// text without the blanks around it
std::string_view trimmed(std::string_view text);

// The words of command into words: false (words incomplete) if a double
// quote isn't closed. Words are separated by spaces and tabs, except inside
// double quotes ("two words" is one word, "" an empty one); \" is a double
// quote that neither starts nor ends one, inside quotes and out. $NAME and
// ${NAME} (NAME: letters, digits and '_', not starting with a digit; or
// "?", the last command's status) are
// replaced by lookup's value, inside double quotes too; the value is never
// split into words. \$ is a '$' that starts no variable. Nothing else is
// special yet: a single quote, a backquote and any other backslash are
// part of the word.
bool split(std::string_view command, std::vector<std::string> &words, Lookup lookup);

} // namespace sh::words
