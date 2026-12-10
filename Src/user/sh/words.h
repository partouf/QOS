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

// How a command of a list follows the one before it
enum class Connector {
	FIRST,		// the first command of the line
	ALWAYS,		// after ';': whatever the last status
	IF_SUCCEEDED,	// after "&&": only if the last status is 0
	IF_FAILED,	// after "||": only if it isn't
};

struct ListedCommand {
	Connector connector;
	std::string_view text;	// still to be split into words, when its turn comes
};

// line cut into its commands at ';', "&&" and "||" outside quotes (and not
// after a backslash); a ';' at the end ends the last command.
// False, with what is wrong in error, for an empty command between two of
// them ("a && && b", "; a", "a ||") or an unclosed double quote.
bool split_list(std::string_view line, std::vector<ListedCommand> &commands, std::string &error);

// The words of command into words: false (words incomplete) if a quote
// isn't closed. Words are separated by spaces and tabs, except inside
// quotes ("two words" is one word, "" an empty one); between single quotes
// everything is as it is ('$PWD; a\b' is one word with no variable and no
// escape); \" is a double
// quote that neither starts nor ends one, inside quotes and out. $NAME and
// ${NAME} (NAME: letters, digits and '_', not starting with a digit; or
// "?", the last command's status) are
// replaced by lookup's value, inside double quotes too; the value is never
// split into words. \$ is a '$' that starts no variable; \;, \& and \| are
// plain characters (sh::words::split_list doesn't separate there). Nothing else is
// special yet: a single quote, a backquote and any other backslash are
// part of the word.
bool split(std::string_view command, std::vector<std::string> &words, Lookup lookup);

} // namespace sh::words
