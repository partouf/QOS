#include "builtins.h"
#include "programs.h"
#include "status.h"

#include "qos/modules/userenv.h"
#include "qos/runtime/clock.h"
#include "qos/runtime/environment.h"
#include "qos/runtime/paths.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"
#include "qos/runtime/system.h"
#include "qos/runtime/user.h"

#include <array>
#include <charconv>
#include <chrono>
#include <string>
#include <time.h>
#include <utility>

// 0 with a module userenv of before users: the shell starts there too
namespace userenv {
[[gnu::weak, gnu::nodirect_extern_access]] std::uint32_t user_text(std::uint32_t uid, UserText which, std::span<char> buffer);
[[gnu::weak, gnu::nodirect_extern_access]] std::uint32_t group_name(std::uint32_t gid, std::span<char> buffer);
} // namespace userenv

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
	const auto text = arguments.front();
	std::uint32_t code = 0;
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), code);
	if (arguments.size() > 1 || text.empty() || error != std::errc{} || end != text.data() + text.size()) {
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
		const auto home = qos::runtime::environment::variable("HOME");
		directory = home && !home->empty() ? *home : "/";
	} else {
		directory = arguments.front();
	}
	const auto changed = qos::runtime::paths::change_working_directory(directory);
	if (!changed) {
		qos::runtime::println(qos::runtime::stream::err(), "sh: cd: {}: {}", directory,
			qos::runtime::paths::describe(changed.error()));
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
			const auto path = qos::runtime::environment::variable("PATH");
			qos::runtime::println(qos::runtime::stream::err(), "which: no {} in ({})", name, path.value_or(""));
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
	qos::runtime::println("{}", qos::runtime::paths::working_directory());
	return done(status::SUCCESS);
}

// uname [-amnrsv]: the system's names (libposix's uname): without an
// option or with -s its name, -n the host's name (etc/hostname), -r its
// release, -v its version, -m the machine, -a all of them
Result uname(const std::span<const std::string_view> arguments)
{
	const auto names = qos::runtime::system::names();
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
	const std::pair<char, const std::string &> fields[] = {
		{'s', names.system}, {'n', names.host}, {'r', names.release}, {'v', names.version}, {'m', names.machine}};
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
	if (!arguments.empty()) {
		qos::runtime::println(qos::runtime::stream::err(), "sh: hostname: usage: hostname");
		return done(status::USAGE);
	}
	qos::runtime::println("{}", qos::runtime::system::names().host);
	return done(status::SUCCESS);
}

// "1000(anna)", or only the number if it has no name
std::string with_name(const std::uint32_t id, const std::string_view name)
{
	return name.empty() ? std::to_string(id) : std::to_string(id) + '(' + std::string{name} + ')';
}

std::string user_with_name(const std::uint32_t uid)
{
	if (&userenv::user_text == nullptr) {
		return std::to_string(uid);
	}
	std::string name(userenv::user_text(uid, userenv::UserText::NAME, {}), '\0');
	userenv::user_text(uid, userenv::UserText::NAME, name);
	return with_name(uid, name);
}

std::string group_with_name(const std::uint32_t gid)
{
	if (&userenv::group_name == nullptr) {
		return std::to_string(gid);
	}
	std::string name(userenv::group_name(gid, {}), '\0');
	userenv::group_name(gid, name);
	return with_name(gid, name);
}

// id: the user and groups the shell runs with, and its clearance (what it may
// change, Docs/FileSys.txt)
Result id(const std::span<const std::string_view> arguments)
{
	if (!arguments.empty()) {
		qos::runtime::println(qos::runtime::stream::err(), "sh: id: usage: id");
		return done(status::USAGE);
	}
	const auto user = qos::runtime::user();
	auto groups = group_with_name(user.gid);
	for (const auto gid : user.groups) {
		groups += ',' + group_with_name(gid);
	}
	qos::runtime::println("uid={} gid={} groups={} clearance={}", user_with_name(user.uid), group_with_name(user.gid), groups,
		qos::runtime::clearance());
	return done(status::SUCCESS);
}

// export [NAME[=value]...]: the variables set (the environment group's,
// which the programs the shell runs share: QOS's shell keeps no others, so
// NAME alone changes nothing); without names every variable, a line each
Result export_variables(const std::span<const std::string_view> arguments)
{
	if (arguments.empty()) {
		std::vector<char> buffer(4096);
		const auto group = qos::runtime::userenv_group();
		auto length = userenv::get_vars(group, buffer);
		if (length != userenv::FAILED && length > buffer.size()) {
			buffer.resize(length);
			length = userenv::get_vars(group, buffer);
		}
		if (length == userenv::FAILED) {
			return done(status::USAGE);
		}
		for (std::string_view rest{buffer.data(), std::min<std::size_t>(length, buffer.size())}; !rest.empty();) {
			const auto end = std::min(rest.find('\0'), rest.size());
			qos::runtime::println("export {}", rest.substr(0, end));
			rest.remove_prefix(std::min(end + 1, rest.size()));
		}
		return done(status::SUCCESS);
	}
	std::vector<std::string> assignments;
	for (const auto argument : arguments) {
		if (programs::is_assignment(argument)) {
			assignments.emplace_back(argument);
		} else if (!programs::is_assignment(std::string{argument} + "=")) {
			qos::runtime::println(qos::runtime::stream::err(), "sh: export: {}: not a name", argument);
			return done(status::USAGE);
		}
	}
	return done(programs::assign(assignments) ? status::SUCCESS : status::USAGE);
}

// unset NAME...: the variables gone from the environment group
Result unset(const std::span<const std::string_view> arguments)
{
	const auto group = qos::runtime::userenv_group();
	bool is_done = true;
	for (const auto name : arguments) {
		is_done = userenv::unset_var(group, name) && is_done;
	}
	return done(is_done ? status::SUCCESS : status::USAGE);
}

// uptime: the time (UTC) and how long since QOS started
Result uptime(const std::span<const std::string_view> arguments)
{
	if (!arguments.empty()) {
		qos::runtime::println(qos::runtime::stream::err(), "sh: uptime: usage: uptime");
		return done(status::USAGE);
	}
	const auto now = qos::runtime::clock::utc();
	const auto since = qos::runtime::clock::monotonic();
	if (!now || !since) {
		qos::runtime::println(qos::runtime::stream::err(), "sh: uptime: the clock can't be read");
		return done(status::FAILURE);
	}
	const auto day_seconds = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::seconds>(*now).count()) % 86400;
	const auto up = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::seconds>(*since).count());
	qos::runtime::println("{:02}:{:02}:{:02} UTC, up {}d {:02}:{:02}:{:02}", day_seconds / 3600, day_seconds / 60 % 60,
		day_seconds % 60, up / 86400, up / 3600 % 24, up / 60 % 60, up % 60);
	return done(status::SUCCESS);
}

// sleep SECONDS: nothing for that long (whole seconds), the core given to
// the others meanwhile
Result sleep(const std::span<const std::string_view> arguments)
{
	std::uint32_t seconds = 0;
	const auto text = arguments.empty() ? std::string_view{} : arguments.front();
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), seconds);
	if (arguments.size() != 1 || text.empty() || error != std::errc{} || end != text.data() + text.size()) {
		qos::runtime::println(qos::runtime::stream::err(), "sh: sleep: usage: sleep SECONDS");
		return done(status::USAGE);
	}
	const timespec wait{.tv_sec = static_cast<time_t>(seconds), .tv_nsec = 0};
	nanosleep(&wait, nullptr);
	return done(status::SUCCESS);
}

// place: what's left when it has no command (the shell takes "place ...
// COMMAND" off before it looks for a builtin: sh::commands)
Result place(const std::span<const std::string_view>)
{
	qos::runtime::println(qos::runtime::stream::err(), "sh: place: a command is missing");
	return done(status::USAGE);
}

Result help(std::span<const std::string_view> arguments);

constexpr std::array BUILTINS{
	Builtin{"cd", cd, "cd [DIRECTORY]: change the working directory ($HOME, or /, without one)"},
	Builtin{"clear", clear, "clear: empty the screen"},
	Builtin{"command", command, "command -v NAME...: what the shell would run for each name"},
	Builtin{"exit", exit, "exit [N]: end the shell with N (without it, $?)"},
	Builtin{"export", export_variables, "export [NAME=VALUE...]: set variables for the shell and what it runs (alone: list them); NAME=VALUE COMMAND: for that command only"},
	Builtin{"false", fail, "false: nothing, status 1"},
	Builtin{"help", help, "help: these lines"},
	Builtin{"hostname", hostname, "hostname: the host's name"},
	Builtin{"id", id, "id: the user, groups and clearance the shell has"},
	Builtin{"place", place, "place [own|shared|any] [clearance N] [terminal N] COMMAND...: start COMMAND on a core of its own, a shared one, or either; with clearance N (yours or one of less privilege); with its streams on terminal N"},
	Builtin{"pwd", pwd, "pwd: the working directory"},
	Builtin{"sleep", sleep, "sleep SECONDS: wait that long"},
	Builtin{"true", succeed, "true: nothing, status 0"},
	Builtin{"uname", uname, "uname [-amnrsv]: the system's names"},
	Builtin{"unset", unset, "unset NAME...: remove variables"},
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
