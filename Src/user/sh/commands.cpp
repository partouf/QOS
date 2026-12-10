#include "commands.h"
#include "programs.h"
#include "status.h"
#include "variables.h"

#include "qos/runtime/print.h"
#include "qos/runtime/stream.h"

#include <errno.h>

#include <string_view>
#include <vector>

namespace sh::commands {

builtins::Result execute(const std::span<const std::string> words)
{
	if (words.empty()) {
		return builtins::Result{builtins::Outcome::CONTINUE, status::last()};
	}
	const std::vector<std::string_view> arguments(words.begin() + 1, words.end());
	if (const auto *builtin = builtins::find(words.front())) {
		const auto result = builtin->run(arguments);
		status::set(result.status);
		return result;
	}
	const auto path = programs::path(words.front());
	if (!path) {
		status::set(errno == EACCES ? status::NOT_EXECUTABLE : status::NOT_FOUND);
		return builtins::Result{builtins::Outcome::CONTINUE, status::last()};
	}
	return builtins::Result{builtins::Outcome::CONTINUE, programs::run(*path, arguments)};
}

std::optional<std::uint32_t> execute_list(const std::span<const words::ListedCommand> commands)
{
	std::vector<std::string> words;
	for (const auto &command : commands) {
		const auto last = status::last();
		if ((command.connector == words::Connector::IF_SUCCEEDED && last != status::SUCCESS)
			|| (command.connector == words::Connector::IF_FAILED && last == status::SUCCESS)) {
			continue;
		}
		if (!words::split(command.text, words, variables::lookup)) {
			qos::runtime::println(qos::runtime::stream::err(), "sh: a double quote isn't closed: {}", command.text);
			status::set(status::USAGE);
			continue;
		}
		const auto result = execute(words);
		if (result.outcome == builtins::Outcome::EXIT) {
			return result.status;
		}
	}
	return std::nullopt;
}

} // namespace sh::commands
