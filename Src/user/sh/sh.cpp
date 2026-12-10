// sh: a minimal shell. Reads one command a line from its standard input
// (sh::terminal::Input: after the prompt "$ " and edited here from a
// terminal, plain lines without a prompt from a file), splits it into words (sh::words), replacing
// $NAME with the variable's value (sh::variables: PWD the working
// directory, the others the environment's), and carries it out: a
// builtin (sh::builtins: "cd", "exit"), or else a program's
// name, looked for in $PATH ("ls"), or path ("./ls" in /bin, "/bin/ls",
// "bin/ls" in /: taken from the working directory) and its arguments, run on a
// shared core while the shell waits (sh::programs). A line with an unclosed
// double quote is refused. $? is the last command's status (sh::status).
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
#include "qos/runtime/stream.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

int main()
{
	using namespace std::literals;
	std::string line;
	std::vector<std::string> words;
	sh::History history;
	sh::terminal::Input input;
	std::uint32_t exit_code = sh::status::SUCCESS;
	for (;;) {
		if (input.is_terminal()) {	// from a file (a script, sshd's commands): no prompt, as POSIX shells
			sh::terminal::show("$ "sv);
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
		if (!sh::words::split(command, words, sh::variables::lookup)) {
			qos::runtime::println(qos::runtime::stream::err(), "sh: a double quote isn't closed: {}", command);
			sh::status::set(sh::status::USAGE);
			continue;
		}
		const auto result = sh::commands::execute(words);
		if (result.outcome == sh::builtins::Outcome::EXIT) {
			exit_code = result.status;
			break;
		}
	}
	return static_cast<int>(exit_code);
}
