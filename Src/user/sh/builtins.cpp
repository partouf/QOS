#include "builtins.h"
#include "programs.h"
#include "status.h"

#include "qos/runtime/print.h"
#include "qos/runtime/stream.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <array>
#include <string>

namespace sh::builtins::detail {

// Going on, with status
Result done(const std::uint32_t status)
{
	return Result{Outcome::CONTINUE, status};
}

// exit [n]: ends the shell with n, or without it with $?
Result exit(const std::span<const std::string_view> arguments)
{
	if (arguments.empty()) {
		return Result{Outcome::EXIT, status::last()};
	}
	const std::string text{arguments.front()};
	char *end = nullptr;
	const auto code = strtoul(text.c_str(), &end, 10);
	if (arguments.size() > 1 || text.empty() || *end != '\0') {
		qos::runtime::println(qos::runtime::stream::err(), "sh: exit: usage: exit [n]");
		return done(status::USAGE);
	}
	return Result{Outcome::EXIT, static_cast<std::uint32_t>(code)};
}

// cd [directory]: the working directory (the environment group's, which
// the programs the shell runs share) changed to directory; without one to
// $HOME, or "/" if HOME isn't set
Result cd(const std::span<const std::string_view> arguments)
{
	if (arguments.size() > 1) {
		qos::runtime::println(qos::runtime::stream::err(), "sh: cd: too many arguments");
		return done(status::USAGE);
	}
	std::string directory;
	if (arguments.empty()) {
		const char *home = getenv("HOME");
		directory = home != nullptr && home[0] != '\0' ? home : "/";
	} else {
		directory = arguments.front();
	}
	if (chdir(directory.c_str()) != 0) {
		qos::runtime::println(qos::runtime::stream::err(), "sh: cd: {}: {}", directory, strerror(errno));
		return done(status::FAILURE);
	}
	return done(status::SUCCESS);
}

// command -v NAME...: for each, what the shell would run: a builtin's
// name, a program's path ("/bin/ls"); nothing for one it wouldn't find.
// Status 0 if it found every one, else 1.
Result command(const std::span<const std::string_view> arguments)
{
	if (arguments.empty() || arguments.front() != "-v") {
		qos::runtime::println(qos::runtime::stream::err(), "sh: command: only -v NAME... is supported");
		return done(status::USAGE);
	}
	auto result = status::SUCCESS;
	for (const auto name : arguments.subspan(1)) {
		if (sh::builtins::find(name) != nullptr) {
			qos::runtime::println(qos::runtime::stream::out(), "{}", name);
		} else if (const auto found = programs::find(name)) {
			qos::runtime::println(qos::runtime::stream::out(), "/{}", *found);
		} else {
			result = status::FAILURE;
		}
	}
	return done(result);
}

// which PROGRAM...: for each, the path of the program the shell would run
// ("/bin/ls"), from $PATH or the working directory; builtins aren't
// programs, so "which cd" finds none. "which: no NAME in (PATH)" on the
// standard error for one it doesn't find. Status 0 if it found every
// one, else 1.
Result which(const std::span<const std::string_view> arguments)
{
	auto result = status::SUCCESS;
	for (const auto name : arguments) {
		if (const auto found = programs::find(name)) {
			qos::runtime::println(qos::runtime::stream::out(), "/{}", *found);
		} else {
			const char *path = getenv("PATH");
			qos::runtime::println(qos::runtime::stream::err(), "which: no {} in ({})", name, path != nullptr ? path : "");
			result = status::FAILURE;
		}
	}
	return done(result);
}

constexpr std::array BUILTINS{
	Builtin{"cd", cd},
	Builtin{"command", command},
	Builtin{"exit", exit},
	Builtin{"which", which},
};

} // namespace sh::builtins::detail

namespace sh::builtins {

const Builtin *find(const std::string_view name)
{
	for (const auto &builtin : detail::BUILTINS) {
		if (builtin.name == name) {
			return &builtin;
		}
	}
	return nullptr;
}

} // namespace sh::builtins
