#include "commands.h"

#include "qos/modules/fs.h"
#include "qos/modules/programs.h"
#include "qos/modules/userenv.h"
#include "qos/runtime/paths.h"
#include "qos/runtime/program.h"
#include "qos/runtime/programs.h"

#include <algorithm>
#include <span>
#include <charconv>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

using namespace std::literals;

namespace sudod::commands::detail {

// Where a bare program name is looked for, in this order: the system's own
// programs first, so nothing in data/bin (anyone's to fill) can stand in
// for one of them; never the caller's $PATH (its to choose)
constexpr std::string_view PROGRAM_DIRECTORIES[] = {"sbin", "bin", "data/bin"};
constexpr int MAX_LINKS = 8;	// as sh and libposix
constexpr std::uint32_t REST = 1000;	// microseconds, while the command takes its environment

constinit std::uint32_t commands_started = 0;

// sudod's own variables ("key=value\0" ...), for the command's environment
std::vector<char> own_variables()
{
	const auto group = qos::runtime::userenv_group();
	const auto size = userenv::get_vars(group, {});
	if (size == userenv::FAILED) {
		return {};
	}
	std::vector<char> variables(size);
	return userenv::get_vars(group, variables) == size ? variables : std::vector<char>{};
}

// sh's exit codes for a command that couldn't be run (Src/user/sh/status.h)
constexpr std::uint32_t NOT_EXECUTABLE = 126;
constexpr std::uint32_t NOT_FOUND = 127;
constexpr std::string_view LINUX = "bin/linux";

// The interpreter a script at path names on its first line ("#!/bin/sh":
// bin/sh, as fs takes it), as sh runs a script; empty if it isn't one
std::string interpreter_of(const std::string_view path)
{
	char start[128];
	const auto got = fs::read(path, 0, start);
	const std::string_view text{start, got == fs::FAILED ? 0 : got};
	if (!text.starts_with("#!")) {
		return {};
	}
	auto line = text.substr(2, text.find('\n') - 2);
	line.remove_prefix(std::min(line.find_first_not_of(" \t"), line.size()));
	line = line.substr(0, line.find_first_of(" \t\r"));
	return qos::runtime::paths::fs_path(line);
}

// The file path leads to, links followed (etc/links.conf: pkg links its
// commands into data/bin), as sh starts it; path itself if it is no link
std::string followed(std::string path)
{
	for (int links = 0; links < MAX_LINKS; ++links) {
		fs::Entry entry{};
		if (!fs::status(path, entry) || entry.type != fs::Type::LINK) {
			return path;
		}
		std::string target(entry.size, '\0');
		const auto length = fs::target(path, target);
		if (length == fs::FAILED || length > target.size()) {
			return path;
		}
		target.resize(length);
		// from the root, or (a link on a volume) from the link's directory
		const auto slash = path.rfind('/');
		path = qos::runtime::paths::fs_path(target.starts_with('/') ? target
			: "/" + (slash == std::string::npos ? std::string{} : path.substr(0, slash + 1)) + target);
	}
	return path;
}

// The program a command names, as fs takes its path (links followed);
// nullopt (and why) if there is no such program to run
std::optional<std::string> program_path(const std::string_view name, const std::string_view directory, std::string &why,
	std::uint32_t &exit_code)
{
	const auto is_program = [](std::string &path) {
		path = followed(path);
		fs::Entry entry{};
		return fs::status(path, entry) && entry.type == fs::Type::REGULAR && (entry.flags & fs::EXECUTABLE) != 0;
	};
	if (name.contains('/')) {
		auto path = qos::runtime::paths::fs_path(name.starts_with('/') ? std::string{name}
			: std::string{directory.empty() ? "/"sv : directory} + "/" + std::string{name});
		if (is_program(path)) {
			return path;
		}
		fs::Entry entry{};
		const bool exists = fs::status(path, entry);
		why = "/" + path + (exists ? ": not executable" : ": no such file");
		exit_code = exists ? NOT_EXECUTABLE : NOT_FOUND;
		return std::nullopt;
	}
	for (const auto place : PROGRAM_DIRECTORIES) {
		auto path = std::string{place} + "/" + std::string{name};
		if (is_program(path)) {
			return path;
		}
	}
	why = std::string{name} + ": not found in /sbin, /bin or /data/bin (give its path)";
	exit_code = NOT_FOUND;
	return std::nullopt;
}

} // namespace sudod::commands::detail

namespace sudod::commands {

Command::~Command()
{
	if (program_ && !exit_code_) {
		static_cast<void>(qos::runtime::end(*program_));
	}
	let_go_of_all();
}

std::uint32_t Command::exit_code_if_not_started() const
{
	return exit_code_if_not_started_;
}

std::string Command::path_of(const std::string_view end) const
{
	return std::string{fs::STREAMS} + "/sudo-" + std::to_string(qos::runtime::program_number()) + '-'
		+ std::to_string(number_) + '-' + std::string{end};
}

void Command::let_go_of_all()
{
	for (auto [path, end, holds] : {std::tuple{&in_, fs::StreamEnd::WRITER, &holds_in_},
		std::tuple{&out_, fs::StreamEnd::READER, &holds_out_}, std::tuple{&err_, fs::StreamEnd::READER, &holds_err_}}) {
		if (*holds) {
			fs::let_go(*path, static_cast<std::uint32_t>(end));
			*holds = false;
		}
	}
}

void Command::kill(const std::vector<std::string> &command, const std::uint32_t clearance)
{
	constexpr std::uint32_t USAGE = 2;
	is_out_open_ = false;
	is_err_open_ = false;
	if (command.size() < 2) {
		own_errors_ = "usage: kill NUMBER...   (the programs' numbers, as tasklist shows them)\n";
		exit_code_ = USAGE;
		return;
	}
	std::vector<std::uint32_t> numbers;
	for (const std::string_view text : std::span{command}.subspan(1)) {
		std::uint32_t number = 0;
		const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
		if (text.empty() || error != std::errc{} || end != text.data() + text.size() || number == 0) {
			own_errors_ = "kill: " + std::string{text} + ": not a program's number\n";
			exit_code_ = USAGE;
			return;
		}
		numbers.push_back(number);
	}
	std::uint32_t status = 0;
	for (const auto number : numbers) {
		const auto text = std::to_string(number);
		const auto its_clearance = programs::clearance(number);
		if (its_clearance < clearance) {	// more privileged than the key grants
			own_errors_ += "kill: " + text + ": has clearance " + std::to_string(its_clearance) + ", beyond what the key grants ("
				+ std::to_string(clearance) + ")\n";
			status = 1;
			continue;
		}
		switch (qos::runtime::end(number)) {
		case qos::run::EndResult::ENDING: own_output_ += "kill: " + text + ": ending\n"; break;
		case qos::run::EndResult::NO_PROGRAM:
			own_errors_ += "kill: " + text + ": no such program\n";
			status = 1;
			break;
		case qos::run::EndResult::NOT_ALLOWED:
			own_errors_ += "kill: " + text + ": refused\n";
			status = 1;
			break;
		}
	}
	exit_code_ = status;
}

bool Command::start(const std::vector<std::string> &command, const std::string_view directory, const std::uint32_t clearance,
	std::string &why)
{
	return start(command, directory, clearance, nullptr, why);
}

bool Command::start_as(const identities::Identity &identity, const std::vector<std::string> &command, std::string &why)
{
	if (!start(command, identity.directory, identity.clearance, &identity, why)) {
		return false;
	}
	presence_.emplace(identity.user.uid);
	return true;
}

std::uint32_t Command::taken_input()
{
	return std::exchange(taken_, 0);
}

bool Command::start(const std::vector<std::string> &command, const std::string_view directory, const std::uint32_t clearance,
	const identities::Identity *identity, std::string &why)
{
	if (command.front() == "kill") {
		kill(command, clearance);
		return true;
	}
	const auto found = detail::program_path(command.front(), directory, why, exit_code_if_not_started_);
	if (!found) {
		return false;
	}
	// as sh starts it: a script by its interpreter (the script's path, then
	// the arguments), a Linux program by bin/linux (its path, then the
	// arguments)
	auto program = *found;
	std::vector<std::string> before;
	if (const auto interpreter = detail::interpreter_of(program); !interpreter.empty()) {
		if (!detail::interpreter_of(interpreter).empty()) {
			why = "/" + program + ": its interpreter /" + interpreter + " is a script";
			exit_code_if_not_started_ = detail::NOT_EXECUTABLE;
			return false;
		}
		before.push_back("/" + program);
		program = interpreter;
	}
	number_ = ++detail::commands_started;
	in_ = path_of("in");
	out_ = path_of("out");
	err_ = path_of("err");
	const auto make = [](const std::string &path, const fs::StreamEnd end, bool &holds) {
		holds = fs::create(path) && fs::hold(path, static_cast<std::uint32_t>(end));
		return holds;
	};
	const bool is_made = make(in_, fs::StreamEnd::WRITER, holds_in_) && make(out_, fs::StreamEnd::READER, holds_out_)
		&& make(err_, fs::StreamEnd::READER, holds_err_);
	bool is_started = false;
	const auto own = identity == nullptr ? detail::own_variables() : std::vector<char>{};
	const auto run = [&](const std::vector<std::string_view> &with) {
		const qos::runtime::Streams streams{.in = in_, .out = out_, .err = err_};
		return identity != nullptr ? qos::runtime::run_as(identity->user, program, with, qos::run::Sharing::ALLOWED, streams, clearance)
			: qos::runtime::run(program, with, qos::run::Sharing::ALLOWED, streams, clearance);
	};
	if (!is_made) {
		why = "no room for another stream";
	} else if (!userenv::offer(identity != nullptr ? std::span<const char>{identity->variables} : own, directory.empty() ? "/"sv : directory)) {
		why = "can't give the command its environment";
	} else {
		std::vector<std::string_view> arguments{before.begin(), before.end()};
		arguments.insert(arguments.end(), command.begin() + 1, command.end());
		auto started = run(arguments);
		if (!started && started.error() == qos::run::Result::LINUX_PROGRAM) {
			const auto full_path = "/" + program;
			arguments.insert(arguments.begin(), full_path);
			program = detail::LINUX;
			started = run(arguments);
		}
		if (started) {
			program_ = *started;
			while (userenv::is_offered() && qos::runtime::status(*program_).status == qos::run::Status::RUNNING) {
				qos::runtime::rest(detail::REST);
			}
			is_started = true;
		} else {
			why = "/" + program + ": " + std::string{qos::runtime::describe(started.error())};
			exit_code_if_not_started_ = started.error() == qos::run::Result::NO_FILE ? detail::NOT_FOUND : detail::NOT_EXECUTABLE;
		}
		static_cast<void>(userenv::withdraw());
	}
	// the names aren't needed any more: the command's ends and sudod's own
	// keep the streams, and they go with the last
	for (const auto *path : {&in_, &out_, &err_}) {
		fs::remove(*path);
	}
	if (!is_started) {
		let_go_of_all();
	}
	return is_started;
}

void Command::add_input(const std::string_view bytes)
{
	if (holds_in_) {
		input_ += bytes;
	} else {
		taken_ += static_cast<std::uint32_t>(bytes.size());
	}
}

void Command::end_input()
{
	is_input_ended_ = true;
}

bool Command::pass_input()
{
	bool has_moved = false;
	while (holds_in_ && !input_.empty()) {
		const auto piece = std::min<std::size_t>(input_.size(), fs::STREAM_PIECE);
		const auto written = fs::write(in_, 0, {input_.data(), piece});
		if (written == fs::NOT_YET) {
			return has_moved;
		}
		if (written == fs::FAILED || written == 0) {	// nobody reads it any more
			taken_ += static_cast<std::uint32_t>(input_.size());
			input_.clear();
			break;
		}
		input_.erase(0, written);
		taken_ += written;
		has_moved = true;
	}
	if (is_input_ended_ && input_.empty() && holds_in_) {
		fs::let_go(in_, static_cast<std::uint32_t>(fs::StreamEnd::WRITER));	// the command reads the rest, then the end
		holds_in_ = false;
	}
	return has_moved;
}

bool Command::take(const std::string &path, bool &is_open, std::string &into, const std::uint32_t room)
{
	if (!is_open || room == 0) {
		return false;
	}
	char buffer[fs::STREAM_PIECE];
	const auto got = fs::read(path, 0, {buffer, std::min<std::size_t>(sizeof(buffer), room)});
	if (got == fs::NOT_YET) {
		return false;
	}
	if (got == 0 || got == fs::FAILED) {
		is_open = false;
		return true;
	}
	into.append(buffer, got);
	return true;
}

bool Command::relay(std::string &output, std::string &errors, const std::uint32_t room)
{
	bool has_moved = !own_output_.empty() || !own_errors_.empty();
	output += own_output_;
	errors += own_errors_;
	own_output_.clear();
	own_errors_.clear();
	has_moved = pass_input() || has_moved;
	has_moved = take(out_, is_out_open_, output, room) || has_moved;
	has_moved = take(err_, is_err_open_, errors, room) || has_moved;
	return has_moved;
}

std::optional<std::uint32_t> Command::exit_code()
{
	if (exit_code_ || !program_ || is_out_open_ || is_err_open_) {
		return exit_code_;
	}
	const auto now = qos::runtime::status(*program_);
	if (now.status == qos::run::Status::ENDED) {
		exit_code_ = now.exit_code;
	} else if (now.status == qos::run::Status::NO_PROGRAM) {
		exit_code_ = 127;
	}
	if (exit_code_) {
		let_go_of_all();
	}
	return exit_code_;
}

} // namespace sudod::commands
