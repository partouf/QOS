#include "commands.h"
#include "programs.h"
#include "status.h"
#include "variables.h"

#include "qos/runtime/print.h"
#include "qos/runtime/stream.h"

#include <errno.h>

#include <string_view>
#include <vector>

namespace sh::commands::detail {

bool split(const std::string_view text, std::vector<words::Command> &pipeline, std::string &error)
{
	std::vector<std::string_view> parts;
	if (!words::split_pipeline(text, parts, error)) {
		return false;
	}
	for (const auto part : parts) {
		if (!words::split(part, pipeline.emplace_back(), variables::lookup, error)) {
			return false;
		}
		if (pipeline.back().words.empty() && parts.size() > 1) {
			error = "a command is missing beside '|'";
			return false;
		}
	}
	return true;
}

// Programs whose streams don't all lead where the shell's do; a builtin among
// them is run by another shell, as this one can't lead its own elsewhere
void run(const std::span<const words::Command> pipeline)
{
	std::vector<programs::Part> parts;
	for (const auto &command : pipeline) {
		auto &part = parts.emplace_back(programs::Part{{}, {}, &command.in, &command.out, &command.err});
		if (command.words.empty()) {
			continue;	// "> FILE" alone
		}
		if (builtins::find(command.words.front()) != nullptr) {
			part.path = "bin/sh";
			part.arguments = {builtins::ONE_BUILTIN};
			part.arguments.insert(part.arguments.end(), command.words.begin(), command.words.end());
			continue;
		}
		const auto path = programs::path(command.words.front());
		if (!path) {
			status::set(errno == EACCES ? status::NOT_EXECUTABLE : status::NOT_FOUND);
			return;
		}
		part.path = *path;
		part.arguments = {command.words.begin() + 1, command.words.end()};
	}
	programs::run(parts);
}

} // namespace sh::commands::detail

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
	std::string error;
	for (const auto &command : commands) {
		const auto last = status::last();
		if ((command.connector == words::Connector::IF_SUCCEEDED && last != status::SUCCESS)
			|| (command.connector == words::Connector::IF_FAILED && last == status::SUCCESS)) {
			continue;
		}
		std::vector<words::Command> pipeline;
		if (!detail::split(command.text, pipeline, error)) {
			qos::runtime::println(qos::runtime::stream::err(), "sh: {}: {}", error, command.text);
			status::set(status::USAGE);
			continue;
		}
		if (pipeline.size() > 1 || pipeline.front().is_redirected()) {
			detail::run(pipeline);
			continue;
		}
		const auto result = execute(pipeline.front().words);
		if (result.outcome == builtins::Outcome::EXIT) {
			return result.status;
		}
	}
	return std::nullopt;
}

} // namespace sh::commands
