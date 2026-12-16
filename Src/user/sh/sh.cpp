// sh: a minimal shell. Reads a line at a time from its standard input
// (sh::terminal::Input: after the prompt, "/data $ " in /data, and edited here from a
// terminal, plain lines without a prompt from a file). A line is a list
// of commands separated by ';', "&&" (the next only if the last one
// succeeded) and "||" (only if it failed) (sh::words::split_list); each
// is split into words when its turn comes, replacing $NAME with the
// variable's value (sh::variables: ? the last status, PWD the working
// directory, the others the environment's), and carried out
// (sh::commands): a builtin (sh::builtins: cd, clear, command -v, exit, false,
// help, hostname, id, pwd, true, uname, uptime, which), or else a program's name, looked for in $PATH
// ("ls"), or path ("./ls" in /bin, "/bin/ls": taken from the working
// directory) and its arguments, run on a shared core while the shell
// waits (sh::programs). Programs joined with '|' run at the same time, what
// one writes the next one reads; "< FILE", "> FILE", ">> FILE", "2> FILE"
// and "2>> FILE" lead a stream to a file. $? is the last command's status (sh::status).
// "exit [n]" ends the shell with n, the end of the input or "exit" alone
// with $?.
#include "builtins.h"
#include "commands.h"
#include "history.h"
#include "status.h"
#include "terminal.h"
#include "variables.h"
#include "words.h"

#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

int main()
{
	using namespace std::literals;
	const std::vector<std::string_view> arguments{qos::runtime::arguments().begin(), qos::runtime::arguments().end()};
	if (arguments.size() > 1 && arguments[0] == sh::builtins::ONE_BUILTIN) {
		const auto *builtin = sh::builtins::find(arguments[1]);
		return static_cast<int>(builtin != nullptr ? builtin->run(std::span{arguments}.subspan(2)).status : sh::status::NOT_FOUND);
	}
	std::string line;
	std::vector<sh::words::ListedCommand> commands;
	sh::History history;
	sh::terminal::Input input;
	std::uint32_t exit_code = sh::status::SUCCESS;
	for (;;) {
		if (input.is_terminal()) {	// from a file (a script, sshd's commands): no prompt, as POSIX shells
			sh::terminal::show(sh::variables::lookup("PWD").value_or("") + " $ ");
		}
		if (!input.next_line(line, history)) {
			exit_code = sh::status::last();
			break;
		}
		const auto command = sh::words::trimmed(line);
		if (command.empty()) {
			continue;
		}
		history.add(std::string{command});
		std::string error;
		if (!sh::words::split_list(command, commands, error)) {
			qos::runtime::println(qos::runtime::stream::err(), "sh: {}: {}", error, command);
			sh::status::set(sh::status::USAGE);
			continue;
		}
		if (const auto exit = sh::commands::execute_list(commands)) {
			exit_code = *exit;
			break;
		}
	}
	return static_cast<int>(exit_code);
}
