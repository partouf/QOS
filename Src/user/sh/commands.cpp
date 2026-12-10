#include "commands.h"
#include "programs.h"
#include "status.h"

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

} // namespace sh::commands
