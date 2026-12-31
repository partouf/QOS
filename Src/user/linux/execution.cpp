// Running a file: the first, and exec (execution.h)
#include "execution.h"
#include "perf_events.h"
#include "elf_file.h"
#include "files.h"
#include "initial_stack.h"
#include "memory.h"
#include "process.h"
#include "socket_streams.h"
#include "sockets.h"
#include "threads.h"
#include "files/paths.h"

#include "qos/modules/programs.h"
#include "qos/modules/userenv.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/programs.h"
#include "qos/runtime/stream.h"

#include <cerrno>
#include <cstdio>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

namespace linux_layer::execution::detail {

using namespace std::literals;

constexpr int MAX_SCRIPTS = 4;		// interpreters that are scripts themselves, as on Linux
constexpr std::size_t FIRST_LINE = 256;	// of a script: what Linux reads of it
constexpr std::uint32_t CANT_RUN = 126;
constexpr std::int32_t LINUX_ELOOP = 40;

void report(const std::string_view path, const std::string_view why)
{
	qos::runtime::println(qos::runtime::stream::err(), "linux: {}: {}", path, why);
}

// "#!/bin/sh -e\n": the interpreter and its one argument, if any
struct Interpreter {
	std::string path;
	std::string argument;
};
Interpreter interpreter_of(std::string_view line)
{
	constexpr auto BLANKS = " \t"sv;
	line = line.substr(2, line.find('\n') - 2);
	const auto first = line.find_first_not_of(BLANKS);
	line = first == line.npos ? ""sv : line.substr(first, line.find_last_not_of(BLANKS) + 1 - first);
	const auto end = line.find_first_of(BLANKS);
	const auto rest = end == line.npos ? line.npos : line.find_first_not_of(BLANKS, end);
	return {std::string{line.substr(0, end)}, rest == line.npos ? std::string{} : std::string{line.substr(rest)}};
}

std::int32_t error_of(const qos::run::Result result)
{
	switch (result) {
	case qos::run::Result::NO_FILE: return ENOENT;
	case qos::run::Result::NOT_EXECUTABLE: return EACCES;
	case qos::run::Result::ARGUMENTS_TOO_BIG: return E2BIG;
	case qos::run::Result::NO_CORE:
	case qos::run::Result::LIST_FULL: return EAGAIN;
	case qos::run::Result::NO_MEMORY: return ENOMEM;
	default: return EINVAL;
	}
}

// A path as RUN takes it: from the root, without the first '/'
std::string from_root(const std::string &path) { return path.starts_with('/') ? path.substr(1) : path; }

// The file behind path's links (data/bin's to the packages), as RUN takes it: RUN follows none
std::string followed(const std::string &path)
{
	const auto place = qos::posix::paths::follow(path);
	return place ? place->path : from_root(path);
}

// Returns only if it doesn't start: minus the error
std::int32_t run_qos_program(const std::string &path, const std::vector<std::string> &arguments,
	const std::vector<std::string> &environment)
{
	constexpr int BETWEEN_LOOKS_MS = 1;
	const std::vector<std::string_view> words{arguments.begin() + (arguments.empty() ? 0 : 1), arguments.end()};	// without its name
	std::vector<qos::posix::descriptors::OpenFile> handed;	// pipes' ends, given to it
	socket_streams::Carrier sockets;
	std::string streams[3];
	for (int descriptor = 0; descriptor < 3; ++descriptor) {
		auto placed = sockets::is_socket(static_cast<std::uint32_t>(descriptor)) ? sockets.place(descriptor, handed)
			: files::stream_for_program(descriptor, handed);
		if (placed.error != 0) {
			qos::posix::pipe_ends::hand_back(handed, false);
			report(path, placed.error == EAGAIN ? "no room for another stream (fs)" : "a pipe's end of the wrong direction as a standard stream");
			return -placed.error;
		}
		streams[descriptor] = from_root(placed.path);
	}
	// its environment and working directory: an environment group of its
	// own with execve's variables (as posix_spawn gives a program its own,
	// userenv::offer), not this program's group (npm's scripts run with
	// node_modules/.bin added to PATH)
	std::string variables;
	for (const auto &variable : environment) {
		if (variable.find('=') != std::string::npos) {
			variables += variable;
			variables += '\0';
		}
	}
	if (!userenv::offer(variables, files::working_directory())) {
		qos::posix::pipe_ends::hand_back(handed, false);
		report(path, "its environment doesn't fit an environment group");
		return -E2BIG;
	}
	const auto started = qos::runtime::run(followed(path), std::span<const std::string_view>{words}, qos::run::Sharing::ALLOWED,
		{.in = streams[0], .out = streams[1], .err = streams[2], .append = true});
	qos::posix::pipe_ends::hand_back(handed, started.has_value());
	sockets.close_given();
	if (started) {	// this program only waits from here on, to end with its exit code: its memory isn't needed
		files::close_for_exec();	// libuv waits for one to close, to know that exec worked
		process::forget_handlers();
		memory::unmap_all();
	}
	auto state = started ? qos::runtime::status(*started) : qos::runtime::ProgramStatus{qos::run::Status::NO_PROGRAM, 0};
	while (sockets.carry(state.status == qos::run::Status::RUNNING, BETWEEN_LOOKS_MS) || state.status == qos::run::Status::RUNNING) {
		state = qos::runtime::status(*started);
	}
	static_cast<void>(userenv::withdraw());	// if it didn't take the offer (not started, or ended first)
	if (!started) {
		report(path, qos::runtime::describe(started.error()));
		return -error_of(started.error());
	}
	qos::runtime::exit(state.exit_code & 0xFF);
}

} // namespace linux_layer::execution::detail

namespace linux_layer::execution {

std::int32_t run(std::string path, std::vector<std::string> arguments, std::vector<std::string> environment)
{
	for (int scripts = 0;; ++scripts) {
		struct stat status;
		if (stat(path.c_str(), &status) != 0) {
			return errno == ENOTDIR ? -ENOTDIR : -ENOENT;
		}
		if (!S_ISREG(status.st_mode)) {
			return -EACCES;
		}
		char start[detail::FIRST_LINE];
		std::size_t size = 0;
		if (const std::unique_ptr<std::FILE, elf_file::Close> file{std::fopen(path.c_str(), "rb")}; file != nullptr) {
			size = std::fread(start, 1, sizeof(start), file.get());
		}
		const std::string_view text{start, size};
		if (text.starts_with("\x7f" "ELF")) {
			break;
		}
		if (!text.starts_with("#!")) {
			return -ENOEXEC;
		}
		if (scripts == detail::MAX_SCRIPTS) {
			return -detail::LINUX_ELOOP;
		}
		auto interpreter = detail::interpreter_of(text);
		if (interpreter.path.empty()) {
			return -ENOEXEC;
		}
		// INTERPRETER [ARGUMENT] PATH, then the script's own arguments
		std::vector<std::string> all{interpreter.path};
		if (!interpreter.argument.empty()) {
			all.push_back(std::move(interpreter.argument));
		}
		all.push_back(std::move(path));
		for (std::size_t i = 1; i < arguments.size(); ++i) {
			all.push_back(std::move(arguments[i]));
		}
		arguments = std::move(all);
		path = files::place_of(interpreter.path.c_str());
	}
	auto program = elf_file::open(path.c_str());
	if (!program) {
		detail::report(path, program.error());
		return -EINVAL;
	}
	if (program->is_qos) {
		return detail::run_qos_program(path, arguments, environment);
	}

	// From here on the program before is gone. What the new one is given
	// stays here: it has the addresses.
	static std::string own_path;
	static std::vector<std::string> own_arguments;
	static std::vector<std::string> own_environment;
	own_path = std::move(path);
	own_arguments = std::move(arguments);
	own_environment = std::move(environment);
	perf_events::enable_for_exec();
	files::close_for_exec();
	process::forget_handlers();
	memory::unmap_all();
	const bool may_write_code = elf_file::may_write_code(*program);
	if (!may_write_code && !programs::drop_jit()) {
		detail::report(own_path, "not signed for a JIT, and the program before it, which is, still has threads");
		qos::runtime::exit(detail::CANT_RUN);
	}
	memory::set_may_write_code(may_write_code);
	const auto image = elf_file::place(*program);
	if (!image) {
		detail::report(own_path, image.error());
		qos::runtime::exit(detail::CANT_RUN);
	}
	*program = {};	// nothing here is given back later: enter() doesn't return
	files::set_program(own_path);
	auto command = "bin/linux " + own_path;	// for programs::origin: bin/ftasklist
	for (std::size_t i = 1; i < own_arguments.size(); ++i) {
		command += ' ' + own_arguments[i];
	}
	programs::set_command(command);
	threads::unlock();	// the system call doesn't end: the new program begins
	initial_stack::enter(*image, own_path, own_arguments, own_environment);
}

std::int32_t run(const char *path, const char *const *arguments, const char *const *environment)
{
	const auto strings_of = [](const char *const *list) {
		std::vector<std::string> strings;
		for (; list != nullptr && *list != nullptr; ++list) {
			strings.emplace_back(*list);
		}
		return strings;
	};
	return path[0] == '\0' ? -ENOENT : run(files::place_of(path), strings_of(arguments), strings_of(environment));
}

} // namespace linux_layer::execution
