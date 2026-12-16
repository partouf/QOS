#include "builtins.h"
#include "programs.h"
#include "status.h"

#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>

#include <array>
#include <string>
#include <utility>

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

// clear: the terminal's screen empty, the cursor at its top
Result clear(const std::span<const std::string_view> arguments)
{
	if (!arguments.empty()) {
		qos::runtime::println(qos::runtime::stream::err(), "sh: clear: no arguments");
		return done(status::USAGE);
	}
	qos::runtime::print("\x1B[2J\x1B[H");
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

// pwd: the working directory
Result pwd(const std::span<const std::string_view> arguments)
{
	if (!arguments.empty()) {
		qos::runtime::println(qos::runtime::stream::err(), "sh: pwd: no arguments");
		return done(status::USAGE);
	}
	char buffer[PATH_MAX];
	if (getcwd(buffer, sizeof buffer) == nullptr) {
		qos::runtime::println(qos::runtime::stream::err(), "sh: pwd: {}", strerror(errno));
		return done(status::FAILURE);
	}
	qos::runtime::println("{}", std::string_view{buffer});
	return done(status::SUCCESS);
}

// uname [-amnrsv]: the system's names (libposix's uname): without an
// option or with -s its name, -n the host's name (etc/hostname), -r its
// release, -v its version, -m the machine, -a all of them
Result uname(const std::span<const std::string_view> arguments)
{
	struct utsname names;
	if (::uname(&names) != 0) {
		qos::runtime::println(qos::runtime::stream::err(), "sh: uname: {}", strerror(errno));
		return done(status::FAILURE);
	}
	std::string wanted;	// the letters asked for, in uname's order
	for (const auto argument : arguments) {
		if (argument.size() < 2 || argument.front() != '-'
			|| argument.substr(1).find_first_not_of("amnrsv") != std::string_view::npos) {
			qos::runtime::println(qos::runtime::stream::err(), "sh: uname: usage: uname [-amnrsv]");
			return done(status::USAGE);
		}
		wanted += argument.substr(1);
	}
	const bool all = wanted.find('a') != std::string::npos;
	const auto is_asked = [&](const char letter) { return all || wanted.find(letter) != std::string::npos; };
	const std::pair<char, const char *> fields[] = {
		{'s', names.sysname}, {'n', names.nodename}, {'r', names.release}, {'v', names.version}, {'m', names.machine}};
	std::string line;
	for (const auto &[letter, text] : fields) {
		if (is_asked(letter) || (wanted.empty() && letter == 's')) {
			if (!line.empty()) {
				line += ' ';
			}
			line += text;
		}
	}
	qos::runtime::println("{}", line);
	return done(status::SUCCESS);
}

// true, false: nothing, with status 0 or 1 (for "&&" and "||")
Result succeed(std::span<const std::string_view>)
{
	return done(status::SUCCESS);
}

Result fail(std::span<const std::string_view>)
{
	return done(status::FAILURE);
}

// hostname: the host's name (etc/hostname, libposix's uname)
Result hostname(const std::span<const std::string_view> arguments)
{
	struct utsname names;
	if (!arguments.empty() || ::uname(&names) != 0) {
		qos::runtime::println(qos::runtime::stream::err(), "sh: hostname: usage: hostname");
		return done(status::USAGE);
	}
	qos::runtime::println("{}", std::string_view{names.nodename});
	return done(status::SUCCESS);
}

// id: the group the shell runs in (QOS has groups, not users: what a
// program may change, Docs/FileSys.txt)
Result id(const std::span<const std::string_view> arguments)
{
	if (!arguments.empty()) {
		qos::runtime::println(qos::runtime::stream::err(), "sh: id: usage: id");
		return done(status::USAGE);
	}
	const auto group = qos::runtime::group();
	qos::runtime::println("group={} (it may change the files of groups {} to 9; QOS has no users)", group, group);
	return done(status::SUCCESS);
}

// uptime: the time (UTC) and how long since QOS started
Result uptime(const std::span<const std::string_view> arguments)
{
	struct timespec now;
	struct timespec since;
	if (!arguments.empty() || clock_gettime(CLOCK_REALTIME, &now) != 0 || clock_gettime(CLOCK_MONOTONIC, &since) != 0) {
		qos::runtime::println(qos::runtime::stream::err(), "sh: uptime: usage: uptime");
		return done(status::USAGE);
	}
	const auto day_seconds = static_cast<std::uint64_t>(now.tv_sec) % 86400;
	const auto up = static_cast<std::uint64_t>(since.tv_sec);
	qos::runtime::println("{:02}:{:02}:{:02} UTC, up {}d {:02}:{:02}:{:02}", day_seconds / 3600, day_seconds / 60 % 60,
		day_seconds % 60, up / 86400, up / 3600 % 24, up / 60 % 60, up % 60);
	return done(status::SUCCESS);
}

Result help(std::span<const std::string_view> arguments);

constexpr std::array BUILTINS{
	Builtin{"cd", cd, "cd [DIRECTORY]: change the working directory ($HOME, or /, without one)"},
	Builtin{"clear", clear, "clear: empty the screen"},
	Builtin{"command", command, "command -v NAME...: what the shell would run for each name"},
	Builtin{"exit", exit, "exit [N]: end the shell with N (without it, $?)"},
	Builtin{"false", fail, "false: nothing, status 1"},
	Builtin{"help", help, "help: these lines"},
	Builtin{"hostname", hostname, "hostname: the host's name"},
	Builtin{"id", id, "id: the group the shell runs in (what it may change)"},
	Builtin{"pwd", pwd, "pwd: the working directory"},
	Builtin{"true", succeed, "true: nothing, status 0"},
	Builtin{"uname", uname, "uname [-amnrsv]: the system's names"},
	Builtin{"uptime", uptime, "uptime: the time and how long the system has run"},
	Builtin{"which", which, "which PROGRAM...: where each program is"},
};

// help: the builtins, and how a line is put together
Result help(const std::span<const std::string_view>)
{
	qos::runtime::println("sh, the QOS shell. A line is commands separated by ';', '&&' (only if the last succeeded)");
	qos::runtime::println("and '||' (only if it failed). Words are split at blanks; \"quoted words\" stay one, with $NAME,");
	qos::runtime::println("${{NAME}}, $? and $PWD replaced; between 'single quotes' nothing is. A name without '/' is");
	qos::runtime::println("looked for in $PATH. \"a | b\": what a writes, b reads. \"< FILE\", \"> FILE\", \">> FILE\" (at its");
	qos::runtime::println("end), \"2> FILE\" and \"2>> FILE\" (the errors) lead a command's streams to files. \"time\" before a command or");
	qos::runtime::println("pipeline: how long it took, and the CPU time of its programs. Builtins:");
	for (const auto &builtin : BUILTINS) {
		qos::runtime::println("  {}", builtin.usage);
	}
	return done(status::SUCCESS);
}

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
