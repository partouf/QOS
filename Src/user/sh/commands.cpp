#include "commands.h"
#include "programs.h"
#include "status.h"
#include "timing.h"
#include "variables.h"

#include "qos/runtime/print.h"
#include "qos/runtime/stream.h"


#include <charconv>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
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

// A command's words after what `place` said: how to start it, and where the
// command itself begins (0 without place)
struct Placed {
	programs::Placement placement;
	std::size_t command_at;
};

// "NAME=value ... COMMAND...": the variables for that program alone (on
// top of the group's), "NAME=value ..." alone the group's own (no command:
// command_at past the words); then "place [own|shared|any] [group N]
// [terminal N] COMMAND...": everything RUN lets a caller choose besides the
// files (redirections do those). What RUN then refuses, it refuses. A
// builtin runs inside the shell: it can't be placed, and its variables are
// set in the group.
std::expected<Placed, std::string> placed(const std::span<const std::string> words)
{
	constexpr std::string_view PLACE = "place";
	std::vector<std::string> variables;
	std::size_t first = 0;
	while (first < words.size() && programs::is_assignment(words[first])) {
		variables.push_back(words[first++]);
	}
	if (first >= words.size() || words[first] != PLACE) {
		Placed plain{{}, first};
		plain.placement.variables = std::move(variables);
		return plain;
	}
	Placed result{{}, first + 1};
	result.placement.variables = std::move(variables);
	const auto number_after = [&](std::uint32_t &number) {
		if (result.command_at + 1 >= words.size()) {
			return false;
		}
		const auto &text = words[result.command_at + 1];
		const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
		result.command_at += 2;
		return error == std::errc{} && end == text.data() + text.size();
	};
	bool has_option = false;
	while (result.command_at < words.size()) {
		const std::string_view word = words[result.command_at];
		if (word == "own" || word == "shared" || word == "any") {
			result.placement.sharing = word == "own" ? qos::run::Sharing::OWN_CORE
				: word == "shared" ? qos::run::Sharing::ONLY : qos::run::Sharing::ALLOWED;
			++result.command_at;
		} else if (word == "clearance" || word == "group") {	// group: its name before
			if (!number_after(result.placement.clearance)) {
				return std::unexpected{"place: clearance takes a number"};
			}
		} else if (word == "terminal") {
			if (!number_after(result.placement.terminal)) {
				return std::unexpected{"place: terminal takes a number"};
			}
		} else {
			break;
		}
		has_option = true;
	}
	if (!has_option) {
		return std::unexpected{"place: say how: own, shared, any, clearance N, terminal N"};
	}
	if (result.command_at >= words.size()) {
		return std::unexpected{"place: a command is missing"};
	}
	if (builtins::find(words[result.command_at]) != nullptr) {
		return std::unexpected{"place: " + words[result.command_at] + " is a builtin: it runs inside sh"};
	}
	return result;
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
		auto &part = parts.emplace_back(programs::Part{{}, {}, &command.in, &command.out, &command.err, {}});
		if (command.words.empty()) {
			continue;	// "> FILE" alone
		}
		const auto how = placed(command.words);
		if (!how) {
			qos::runtime::println(qos::runtime::stream::err(), "sh: {}", how.error());
			status::set(status::USAGE);
			return;
		}
		if (how->command_at >= command.words.size()) {
			qos::runtime::println(qos::runtime::stream::err(), "sh: a command is missing after its variables");
			status::set(status::USAGE);
			return;
		}
		part.placement = how->placement;
		const std::span<const std::string> words{command.words.begin() + static_cast<std::ptrdiff_t>(how->command_at),
			command.words.end()};
		if (builtins::find(words.front()) != nullptr) {
			part.path = "bin/sh";
			part.arguments = {builtins::ONE_BUILTIN};
			part.arguments.insert(part.arguments.end(), words.begin(), words.end());
			continue;
		}
		const auto path = programs::path(words.front());
		if (!path) {
			status::set(path.error() == programs::NotRun::NOT_EXECUTABLE ? status::NOT_EXECUTABLE : status::NOT_FOUND);
			return;
		}
		part.path = *path;
		part.arguments = {words.begin() + 1, words.end()};
	}
	programs::run(parts);
}

} // namespace sh::commands::detail

namespace sh::commands {

builtins::Result execute(const std::span<const std::string> all_words)
{
	if (all_words.empty()) {
		return builtins::Result{builtins::Outcome::CONTINUE, status::last()};
	}
	const auto how = detail::placed(all_words);
	if (!how) {
		qos::runtime::println(qos::runtime::stream::err(), "sh: {}", how.error());
		status::set(status::USAGE);
		return builtins::Result{builtins::Outcome::CONTINUE, status::last()};
	}
	if (how->command_at >= all_words.size() || builtins::find(all_words[how->command_at]) != nullptr) {
		// only assignments, or a builtin's: the group's variables (QOS's shell has no others)
		if (!programs::assign(how->placement.variables)) {
			status::set(status::USAGE);
			return builtins::Result{builtins::Outcome::CONTINUE, status::last()};
		}
		if (how->command_at >= all_words.size()) {
			status::set(status::SUCCESS);
			return builtins::Result{builtins::Outcome::CONTINUE, status::last()};
		}
	}
	const auto words = all_words.subspan(how->command_at);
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
	return builtins::Result{builtins::Outcome::CONTINUE, programs::run(*path, arguments, how->placement)};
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
