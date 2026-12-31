// sh: a minimal shell. Reads a line at a time from its standard input
// (sh::terminal::Input: after the prompt, "/data $ " in /data, and edited here from a
// terminal, plain lines without a prompt from a file). A line is a list
// of commands separated by ';', "&&" (the next only if the last one
// succeeded) and "||" (only if it failed) (sh::words::split_list); each
// is split into words when its turn comes, replacing $NAME with the
// variable's value (sh::variables: ? the last status, PWD the working
// directory, the others the environment's), and carried out
// (sh::commands): a builtin (sh::builtins), or else a program's name, looked for in $PATH
// ("ls"), or path ("./ls" in /bin, "/bin/ls": taken from the working
// directory) and its arguments, run on a shared core while the shell
// waits (sh::programs). Programs joined with '|' run at the same time, what
// one writes the next one reads; "< FILE", "> FILE", ">> FILE", "2> FILE"
// and "2>> FILE" lead a stream to a file. $? is the last command's status (sh::status).
// "sh -c COMMANDS" carries out those lines and ends with the last status;
// "sh FILE [ARGUMENTS]" the lines of the script FILE, its arguments $1 ..
// $9 ($0 the script, $# how many, $* and $@ all), as does a file whose
// first line is "#!/bin/sh" run by name (sh::programs). A line starting
// with '#' is a comment.
// "exit [n]" ends the shell with n, the end of the input or "exit" alone
// with $?.
#include "builtins.h"
#include "commands.h"
#include "history.h"
#include "status.h"
#include "terminal.h"
#include "variables.h"
#include "words.h"

#include "qos/modules/fs.h"
#include "qos/runtime/paths.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace sh::detail {

// One line carried out; its exit code if it ends the shell
std::optional<std::uint32_t> execute_line(const std::string_view line, History &history)
{
	const auto command = words::trimmed(line);
	if (command.empty() || command.front() == '#') {
		return std::nullopt;
	}
	history.add(std::string{command});
	std::vector<words::ListedCommand> commands;
	std::string error;
	if (!words::split_list(command, commands, error)) {
		qos::runtime::println(qos::runtime::stream::err(), "sh: {}: {}", error, command);
		status::set(status::USAGE);
		return std::nullopt;
	}
	return commands::execute_list(commands);
}

// sh -c TEXT: its lines, then done; the standard input is the commands'
std::uint32_t execute_text(std::string_view text)
{
	History history;
	while (!text.empty()) {
		const auto line = text.substr(0, text.find('\n'));
		text.remove_prefix(std::min(line.size() + 1, text.size()));
		if (const auto exit = execute_line(line, history)) {
			return *exit;
		}
	}
	return status::last();
}

// The whole file at path (from the working directory); nullopt if it can't be read
std::optional<std::string> file_text(const std::string_view path)
{
	const auto place = qos::runtime::paths::fs_path(path);
	const auto size = fs::size(place);	// (of the file behind a link)
	if (size == fs::NO_SIZE) {
		return std::nullopt;
	}
	std::string text(size, '\0');
	const auto got = fs::read(place, 0, text);
	if (got == fs::FAILED) {
		return std::nullopt;
	}
	text.resize(got);
	return text;
}

// sh FILE ARGUMENTS: the script's lines, its arguments for $1 ..
std::uint32_t execute_script(const std::span<const std::string_view> path_and_arguments)
{
	const auto text = file_text(path_and_arguments[0]);
	if (!text) {
		qos::runtime::println(qos::runtime::stream::err(), "sh: {}: can't be read", path_and_arguments[0]);
		return status::NOT_FOUND;
	}
	variables::set_arguments(path_and_arguments);
	return execute_text(*text);
}

} // namespace sh::detail

int main()
{
	using namespace std::literals;
	const std::vector<std::string_view> arguments{qos::runtime::arguments().begin(), qos::runtime::arguments().end()};
	if (arguments.size() > 1 && arguments[0] == sh::builtins::ONE_BUILTIN) {
		const auto *builtin = sh::builtins::find(arguments[1]);
		return static_cast<int>(builtin != nullptr ? builtin->run(std::span{arguments}.subspan(2)).status : sh::status::NOT_FOUND);
	}
	if (!arguments.empty()) {
		if (arguments[0] != "-c"sv) {
			return static_cast<int>(sh::detail::execute_script(arguments));
		}
		if (arguments.size() != 2) {
			qos::runtime::println(qos::runtime::stream::err(), "usage: sh [-c COMMANDS | FILE [ARGUMENTS]]");
			return sh::status::USAGE;
		}
		return static_cast<int>(sh::detail::execute_text(arguments[1]));
	}
	std::string line;
	sh::History history;
	sh::terminal::Input input;
	for (;;) {
		if (input.is_terminal()) {	// from a file (a script): no prompt, as POSIX shells
			sh::terminal::show(sh::variables::lookup("PWD").value_or("") + " $ ");
		}
		if (!input.next_line(line, history)) {
			return static_cast<int>(sh::status::last());
		}
		if (const auto exit = sh::detail::execute_line(line, history)) {
			return static_cast<int>(*exit);
		}
	}
}
