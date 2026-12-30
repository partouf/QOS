#include "programs.h"
#include "status.h"
#include "timing.h"

#include "qos/modules/fs.h"
#include "qos/modules/userenv.h"
#include "qos/runtime/environment.h"
#include "qos/runtime/paths.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/programs.h"
#include "qos/runtime/stream.h"

#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

namespace sh::programs::detail {

// Between two looks at the programs, in microseconds
std::uint32_t rest_time()
{
	constexpr std::uint32_t USUAL = 10000;
	constexpr std::uint32_t TIMING = 500;	// what is added to the time
	return timing::is_timing() ? TIMING : USUAL;
}

// What is at path (from the working directory); nullopt if nothing is
std::optional<fs::Entry> entry_at(const std::string_view path)
{
	fs::Entry entry;
	if (!fs::status(qos::runtime::paths::fs_path(path), entry)) {
		return std::nullopt;
	}
	return entry;
}

// The file a path leads to, as fs takes it (from the root, no leading
// '/'), links followed (etc/links.conf, Docs/FsLayers.md): QKernel then
// starts the file itself, so it finds the program's libraries from the
// file's own directory, not the link's. nullopt if nothing is there, or
// the links go round
std::optional<std::string> followed(const std::string_view path)
{
	constexpr int MAX_LINKS = 8;	// as libposix
	auto place = qos::runtime::paths::fs_path(path);
	for (int links = 0; links <= MAX_LINKS; ++links) {
		fs::Entry entry;
		if (!fs::status(place, entry)) {
			return std::nullopt;
		}
		if (entry.type != fs::Type::LINK) {
			return place;
		}
		std::string target(entry.size, '\0');
		const auto length = fs::target(place, target);
		if (length == fs::FAILED || length > target.size()) {
			return std::nullopt;
		}
		target.resize(length);
		// from the root, or (a link on a volume, as symlink made it: npm's
		// node_modules/.bin) from the link's directory
		const auto slash = place.rfind('/');
		place = qos::runtime::paths::fs_path(target.starts_with('/') ? target
			: "/" + (slash == std::string::npos ? std::string{} : place.substr(0, slash + 1)) + target);
	}
	return std::nullopt;
}

// The file a path leads to (followed) if it may be run (a file marked
// fs::EXECUTABLE)
std::optional<std::string> runnable(const std::string_view path)
{
	auto place = followed(path);
	fs::Entry entry;
	if (!place || !fs::status(*place, entry) || entry.type != fs::Type::REGULAR || (entry.flags & fs::EXECUTABLE) == 0) {
		return std::nullopt;
	}
	return place;
}

// name in the first directory of $PATH that has it as an executable file
// (through links too), the file as QOS runs it (from the root, without a
// leading '/')
std::optional<std::string> search_path(const std::string_view name)
{
	const auto variable = qos::runtime::environment::variable("PATH");
	if (!variable) {
		return std::nullopt;
	}
	const std::string_view directories{*variable};
	std::size_t at = 0;
	while (at <= directories.size()) {
		const auto colon = directories.find(':', at);
		const auto end = colon == std::string_view::npos ? directories.size() : colon;
		const auto directory = directories.substr(at, end - at);
		std::string candidate{directory.empty() ? "." : directory};
		candidate += '/';
		candidate += name;
		if (auto place = runnable(candidate)) {
			return place;
		}
		at = end + 1;
	}
	return std::nullopt;
}

// Where one program's streams lead, as RUN takes it; empty: the shell's
struct Places {
	std::string in;
	std::string out;
	std::string err;
};

// The file of a redirection made ready into place: one to read must be
// there, one to write is made, or emptied unless it is appended to (a file
// of the shell's clearance or a higher number, as fs lets it change). False,
// with a message, if it can't be used.
bool prepare(const words::Redirection &redirection, const bool is_read, std::string &place)
{
	if (redirection.path.empty()) {
		return true;
	}
	const auto refuse = [&redirection](const std::string_view why) {
		qos::runtime::println(qos::runtime::stream::err(), "sh: {}: {}", redirection.path, why);
		return false;
	};
	const auto path = qos::runtime::paths::fs_path(redirection.path);
	for (const std::string_view own : {"tmp/", "dev/", "proc/"}) {
		if (path.starts_with(own)) {
			return refuse("each program has its own there");
		}
	}
	const auto entry = entry_at(redirection.path);
	if (entry && entry->type == fs::Type::DIRECTORY) {
		return refuse("a directory");
	}
	if (is_read) {
		const auto allowed = qos::runtime::paths::access(path, fs::MAY_READ);
		if (allowed == fs::AccessResult::REFUSED) {
			return refuse("not allowed to read it");
		}
		if (!entry) {
			return refuse("no such file");
		}
	} else if (entry) {
		if ((entry->flags & fs::CORE) != 0) {
			return refuse("a core file, never written");
		}
		if (entry->clearance < qos::runtime::clearance()) {
			return refuse(fmt::format("requires clearance {}, the shell has clearance {}", entry->clearance, qos::runtime::clearance()));
		}
		if (qos::runtime::paths::access(path, fs::MAY_WRITE) == fs::AccessResult::REFUSED) {
			return refuse("not allowed to write it");
		}
		if (!redirection.append && !fs::truncate(path, 0)) {
			return refuse("can't be emptied");
		}
	} else if (!fs::create(path)) {
		return refuse("can't be made there");
	}
	place = path;
	return true;
}

// Streams of fs between the programs of a pipeline: their names go when
// the programs are started, each then ends with the programs at its ends
class Between {
public:
	Between() = default;
	Between(const Between &) = delete;
	Between &operator=(const Between &) = delete;
	~Between()
	{
		for (const auto &path : paths_) {
			fs::remove(path);
		}
	}
	// A new one's path; empty if there is no room
	std::string make()
	{
		static std::uint32_t made = 0;
		auto path = std::string{fs::STREAMS} + '/' + std::to_string(qos::runtime::program_number()) + '-'
			+ std::to_string(++made);
		if (!fs::create(path)) {
			return {};
		}
		return paths_.emplace_back(std::move(path));
	}

private:
	std::vector<std::string> paths_;
};

// The group's variables with assignments on top, offered for the next
// program started (as posix_spawn does): false if they don't fit
bool offer_with(const std::span<const std::string> assignments)
{
	std::string variables;
	std::vector<char> buffer(4096);
	const auto group = qos::runtime::userenv_group();
	for (;;) {
		const auto length = userenv::get_vars(group, buffer);
		if (length == userenv::FAILED) {
			break;
		}
		if (length <= buffer.size()) {
			variables.assign(buffer.data(), length);
			break;
		}
		buffer.resize(length);
	}
	for (const auto &assignment : assignments) {	// of two with one key, the last counts
		variables += assignment;
		variables += '\0';
	}
	return userenv::offer(variables, {});
}

// Until the program started took the offer (its runtime does, first
// thing); withdrawn if it didn't start or ended first
void wait_taken(const std::uint32_t program, const bool is_started)
{
	constexpr std::uint32_t REST_MICROSECONDS = 100;
	if (!is_started) {
		userenv::withdraw();
		return;
	}
	while (userenv::is_offered()) {
		if (qos::runtime::status(program).status != qos::run::Status::RUNNING) {
			userenv::withdraw();
			return;
		}
		qos::runtime::rest(REST_MICROSECONDS);
	}
}

// The interpreter a script at path names on its first line ("#!/bin/sh":
// bin/sh, as QOS runs it), and the one argument Linux allows after it
// ("#!/bin/sh -e": "-e"); "#!/usr/bin/env NAME": NAME found in $PATH, as
// env would (QOS has no /usr/bin/env). Empty if path isn't a script (or
// NAME isn't found).
struct Interpreter {
	std::string path;
	std::string argument;
};
Interpreter interpreter_of(const std::string_view path)
{
	char start[256];
	const auto got = fs::read(path, 0, start);
	const std::string_view text{start, got == fs::FAILED ? 0 : got};
	if (!text.starts_with("#!")) {
		return {};
	}
	auto line = text.substr(2, text.find('\n') - 2);
	while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) {
		line.remove_suffix(1);
	}
	line.remove_prefix(std::min(line.find_first_not_of(" \t"), line.size()));
	const auto end = std::min(line.find_first_of(" \t"), line.size());
	auto argument = line.substr(end);
	argument.remove_prefix(std::min(argument.find_first_not_of(" \t"), argument.size()));
	Interpreter found{qos::runtime::paths::fs_path(line.substr(0, end)), std::string{argument}};
	constexpr std::string_view ENV = "usr/bin/env";
	if (found.path == ENV && !found.argument.empty()) {
		const auto name = found.argument.substr(0, found.argument.find_first_of(" \t"));
		const auto on_path = sh::programs::path(name);
		return on_path ? Interpreter{*on_path, {}} : Interpreter{};
	}
	return found;
}

// The program at path started; a script by its interpreter (its path
// first, then its arguments); a Linux program, as QKernel says it is, by
// bin/linux: its full path, then its arguments. Its number; nullopt, with a
// message, if it can't be started (why: the status for that).
std::optional<std::uint32_t> start(const std::string_view path, const std::span<const std::string_view> arguments,
	const qos::runtime::Streams &streams, const Placement &placement, std::uint32_t &why)
{
	auto to_terminal = streams;
	if (placement.terminal != qos::run::CALLERS_STREAMS) {
		to_terminal.terminal = placement.terminal;
	}
	constexpr std::string_view LINUX = "bin/linux";
	if (const auto interpreter = interpreter_of(path); !interpreter.path.empty()) {
		if (!interpreter_of(interpreter.path).path.empty()) {
			qos::runtime::println(qos::runtime::stream::err(), "sh: /{}: its interpreter /{} is a script", path, interpreter.path);
			why = status::NOT_EXECUTABLE;
			return std::nullopt;
		}
		const auto full_path = '/' + std::string{path};
		std::vector<std::string_view> for_it;
		if (!interpreter.argument.empty()) {
			for_it.push_back(interpreter.argument);
		}
		for_it.push_back(full_path);
		for_it.insert(for_it.end(), arguments.begin(), arguments.end());
		return start(interpreter.path, for_it, streams, placement, why);
	}
	const bool has_variables = !placement.variables.empty();
	if (has_variables && !detail::offer_with(placement.variables)) {
		qos::runtime::println(qos::runtime::stream::err(), "sh: /{}: its variables don't fit an environment group", path);
		why = status::USAGE;
		return std::nullopt;
	}
	auto started = qos::runtime::run(path, arguments, placement.sharing, to_terminal, placement.clearance);
	auto refused = path;
	if (!started && started.error() == qos::run::Result::LINUX_PROGRAM) {
		const auto full_path = '/' + std::string{path};
		std::vector<std::string_view> for_linux{full_path};
		for_linux.insert(for_linux.end(), arguments.begin(), arguments.end());
		started = qos::runtime::run(LINUX, for_linux, placement.sharing, to_terminal, placement.clearance);
		refused = LINUX;
	}
	if (has_variables) {
		detail::wait_taken(started ? *started : 0, started.has_value());
	}
	if (!started) {
		qos::runtime::println(qos::runtime::stream::err(), "sh: /{}: {}", refused, qos::runtime::describe(started.error()));
		why = started.error() == qos::run::Result::NO_FILE ? status::NOT_FOUND : status::NOT_EXECUTABLE;
		return std::nullopt;
	}
	return *started;
}

struct Started {
	std::uint32_t program;
	bool has_ended;
	std::uint32_t exit_code;
};

// Until all of them ended
void wait_for(std::vector<Started> &programs)
{
	for (;;) {
		bool all = true;
		for (auto &one : programs) {
			if (one.has_ended) {
				continue;
			}
			const auto now = qos::runtime::status(one.program);
			one.has_ended = now.status != qos::run::Status::RUNNING;
			one.exit_code = now.exit_code;
			if (one.has_ended) {
				timing::count(one.program);
			}
			all = all && one.has_ended;
		}
		if (all) {
			return;
		}
		qos::runtime::rest(rest_time());
	}
}

} // namespace sh::programs::detail

namespace sh::programs {

std::expected<std::string, NotRun> find(const std::string_view command)
{
	if (command.find('/') == std::string_view::npos) {
		auto found = detail::search_path(command);
		if (!found) {
			return std::unexpected{NotRun::NOT_FOUND};
		}
		return *std::move(found);
	}
	auto place = detail::runnable(command);
	if (!place) {
		return std::unexpected{detail::entry_at(command) ? NotRun::NOT_EXECUTABLE : NotRun::NOT_FOUND};
	}
	return *std::move(place);
}

std::expected<std::string, NotRun> path(const std::string_view command)
{
	auto found = find(command);
	if (!found) {
		if (command.find('/') == std::string_view::npos) {
			qos::runtime::println(qos::runtime::stream::err(), "sh: {}: command not found", command);
		} else {
			qos::runtime::println(qos::runtime::stream::err(), "sh: {}: {}", command,
				found.error() == NotRun::NOT_EXECUTABLE ? "not executable" : "no such file");
		}
	}
	return found;
}

std::uint32_t run(const std::string_view path, const std::span<const std::string_view> arguments,
	const Placement &placement)
{
	std::uint32_t why = status::SUCCESS;
	const auto started = detail::start(path, arguments, {}, placement, why);
	if (!started) {
		status::set(why);
		return status::last();
	}
	status::started(*started);
	auto now = qos::runtime::status(*started);
	while (now.status == qos::run::Status::RUNNING) {
		qos::runtime::rest(detail::rest_time());
		now = qos::runtime::status(*started);
	}
	timing::count(*started);
	if (now.status == qos::run::Status::ENDED) {
		status::ended(now.exit_code);
		if (now.exit_code != 0) {
			qos::runtime::println(qos::runtime::stream::err(), "sh: /{}: exit code {}", path, now.exit_code);
		}
	}
	return status::last();
}

void run(const std::span<const Part> pipeline)
{
	std::vector<detail::Places> places(pipeline.size());
	for (std::size_t i = 0; i < pipeline.size(); ++i) {
		if (!detail::prepare(*pipeline[i].in, true, places[i].in) || !detail::prepare(*pipeline[i].out, false, places[i].out)
			|| !detail::prepare(*pipeline[i].err, false, places[i].err)) {
			status::set(status::FAILURE);
			return;
		}
	}
	if (pipeline.front().path.empty()) {
		status::set(status::SUCCESS);
		return;
	}
	std::vector<detail::Started> started;
	std::uint32_t not_started = status::SUCCESS;
	{
		detail::Between between;
		for (std::size_t i = 0; i + 1 < pipeline.size(); ++i) {
			const auto stream = between.make();
			if (stream.empty()) {
				qos::runtime::println(qos::runtime::stream::err(), "sh: no room for another pipe");
				status::set(status::FAILURE);
				return;
			}
			if (places[i].out.empty()) {
				places[i].out = stream;
			}
			if (places[i + 1].in.empty()) {
				places[i + 1].in = stream;
			}
		}
		for (std::size_t i = 0; i < pipeline.size() && not_started == status::SUCCESS; ++i) {
			const auto &part = pipeline[i];
			// append: what isn't to be kept is gone already
			const auto program = detail::start(part.path, part.arguments,
				{.in = places[i].in, .out = places[i].out, .err = places[i].err, .append = true}, part.placement, not_started);
			if (program) {
				started.push_back({*program, false, 0});
			}
		}
	}
	detail::wait_for(started);
	if (not_started != status::SUCCESS) {
		status::set(not_started);
		return;
	}
	const auto code = started.back().exit_code;
	status::set(code);
	if (code != 0) {
		qos::runtime::println(qos::runtime::stream::err(), "sh: /{}: exit code {}", pipeline.back().path, code);
	}
}

bool is_assignment(const std::string_view word)
{
	const auto equals = word.find('=');
	if (equals == std::string_view::npos || equals == 0) {
		return false;
	}
	const auto name = word.substr(0, equals);
	const auto is_start = [](const char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; };
	return is_start(name.front())
		&& std::ranges::all_of(name, [&is_start](const char c) { return is_start(c) || (c >= '0' && c <= '9'); });
}

bool assign(const std::span<const std::string> assignments)
{
	const auto group = qos::runtime::userenv_group();
	for (const std::string_view assignment : assignments) {
		const auto equals = assignment.find('=');
		if (!userenv::set_var(group, assignment.substr(0, equals), assignment.substr(equals + 1))) {
			qos::runtime::println(qos::runtime::stream::err(), "sh: {}: can't be set", assignment.substr(0, equals));
			return false;
		}
	}
	return true;
}

} // namespace sh::programs
