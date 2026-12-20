// A command line into words
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sh::words {

// The value of the variable called name; nullopt to leave "$name" as it
// was written. For @, the words separated by '\0': each its own word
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

// A command of such a list cut into the commands of its pipeline at '|'
// outside quotes (and not after a backslash); one if there is no '|'. False,
// with what is wrong in error, if one of them is empty.
bool split_pipeline(std::string_view text, std::vector<std::string_view> &commands, std::string &error);

// A file a standard stream leads to ("> FILE"); an empty path: none named
struct Redirection {
	std::string path;
	bool append = false;	// ">>": at its end; else it is emptied first
};

// A command's words, and where its standard streams lead
struct Command {
	std::vector<std::string> words;
	Redirection in;
	Redirection out;
	Redirection err;

	bool is_redirected() const { return !in.path.empty() || !out.path.empty() || !err.path.empty(); }
};

// text into command: false, with what is wrong in error, if a quote isn't
// closed or a redirection names no file. Words are separated by spaces and
// tabs, except inside
// quotes ("two words" is one word, "" an empty one); between single quotes
// everything is as it is ('$PWD; a\b' is one word with no variable and no
// escape); \" is a double
// quote that neither starts nor ends one, inside quotes and out. $NAME and
// ${NAME} (NAME: letters, digits and '_', not starting with a digit; or
// "?", the last command's status) are
// replaced by lookup's value, inside double quotes too; the value is never
// split into words. Outside quotes "< FILE", "> FILE", ">> FILE", "2> FILE"
// and "2>> FILE" (with or without the blank) say where a stream leads, the
// last one for each counts. \$ is a '$' that starts no variable; \;, \&,
// \|, \< and \> are plain characters. Nothing else is
// special yet: a backquote and any other backslash are
// part of the word.
bool split(std::string_view text, Command &command, Lookup lookup, std::string &error);

} // namespace sh::words
