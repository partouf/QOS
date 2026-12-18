#include "commands.h"
#include "programs.h"
#include "status.h"
#include "timing.h"
#include "variables.h"

#include "qos/runtime/print.h"
#include "qos/runtime/stream.h"


#include <string_view>
#include <vector>

namespace sh::commands::detail {

// Whether a pipeline starts with the word time, which is taken off
bool take_time(std::string_view &text)
{
	constexpr std::string_view TIME = "time";
	if (!text.starts_with(TIME) || (text.size() > TIME.size() && text[TIME.size()] != ' ' && text[TIME.size()] != '\t')) {
		return false;
	}
	text = words::trimmed(text.substr(TIME.size()));
	return true;
}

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
			status::set(path.error() == programs::NotRun::NOT_EXECUTABLE ? status::NOT_EXECUTABLE : status::NOT_FOUND);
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
		status::set(path.error() == programs::NotRun::NOT_EXECUTABLE ? status::NOT_EXECUTABLE : status::NOT_FOUND);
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
		auto text = command.text;
		const bool is_timed = detail::take_time(text);
		std::vector<words::Command> pipeline;
		if (is_timed && text.empty()) {
			qos::runtime::println(qos::runtime::stream::err(), "sh: time: a command is missing");
			status::set(status::USAGE);
			continue;
		}
		if (!detail::split(text, pipeline, error)) {
			qos::runtime::println(qos::runtime::stream::err(), "sh: {}: {}", error, command.text);
			status::set(status::USAGE);
			continue;
		}
		if (is_timed) {
			timing::start();
		}
		builtins::Result result{builtins::Outcome::CONTINUE, status::SUCCESS};
		if (pipeline.size() > 1 || pipeline.front().is_redirected()) {
			detail::run(pipeline);
		} else {
			result = execute(pipeline.front().words);
		}
		if (is_timed) {
			timing::report();
		}
		if (result.outcome == builtins::Outcome::EXIT) {
			return result.status;
		}
	}
	return std::nullopt;
}

} // namespace sh::commands
