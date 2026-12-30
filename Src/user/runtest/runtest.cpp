// runtest [writer]: starting programs from a program (the system calls RUN
// and STATUS, qos/runtime/programs.h, Docs/StartingPrograms.md). Without
// arguments: RUN's answers for what can't start (no such file, not
// executable, a bad request), STATUS for a number nobody has, a child's
// exit code (bin/ls of a name that doesn't exist: 1), a child writing a
// named file, and a shared file position: it starts itself as "writer"
// with its OUT led to a file; the writer writes a line, starts bin/echo,
// which takes over that OUT, waits for it and writes another line, so the
// file must hold the three lines in order. And a program written by a
// program, as a downloaded one would be: a copy of bin/echo is refused
// (NOT_EXECUTABLE) until fs::set_flags marks it executable, then runs;
// copies that say they are something else are refused (NOT_FOR_QOS,
// OTHER_SYSTEM_CALLS, LINUX_PROGRAM, OTHER_PROCESSOR).
// Exits with the number of
// checks that failed. Children run on any processor (Sharing::ALLOWED);
// with none free it tries again, as a caller of RUN must.
#include "qos/abi/program_note.h"
#include "qos/abi/run.h"
#include "qos/modules/programs.h"
#include "qos/runtime/user.h"
#include "qos/abi/syscall.h"
#include "qos/modules/fs.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/programs.h"
#include "qos/runtime/system_call.h"

#include <array>
#include <sys/wait.h>
#include <unistd.h>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <initializer_list>
#include <string>
#include <string_view>

namespace runtest::detail {

using namespace std::literals;

constexpr std::string_view OUTPUT = "data/test/runout.txt";	// on the test disk (tools/make_test_disk.sh)
constexpr std::string_view COPY = "data/test/runcopy";
constexpr std::uint32_t REST = 10000;			// microseconds between two looks
constexpr std::uint32_t PATIENCE = 3000;		// looks: 30 s

int failures = 0;

void check(const std::string_view name, const bool passed)
{
	qos::runtime::println("{} {}", passed ? "pass"sv : "FAIL"sv, name);
	if (!passed) {
		++failures;
	}
}

// Started, trying again while no processor is free
std::expected<std::uint32_t, qos::run::Result> start(const std::string_view path,
	const std::initializer_list<std::string_view> arguments, const qos::runtime::Streams &streams = {})
{
	for (std::uint32_t look = 0;; ++look) {
		const auto started = qos::runtime::run(path, arguments, qos::run::Sharing::ALLOWED, streams);
		if (started || started.error() != qos::run::Result::NO_CORE || look == PATIENCE) {
			return started;
		}
		qos::runtime::rest(REST);
	}
}

// The program's status once it isn't RUNNING (or RUNNING after PATIENCE)
qos::runtime::ProgramStatus wait_for(const std::uint32_t program)
{
	auto status = qos::runtime::status(program);
	for (std::uint32_t look = 0; status.status == qos::run::Status::RUNNING && look < PATIENCE; ++look) {
		qos::runtime::rest(REST);
		status = qos::runtime::status(program);
	}
	return status;
}

bool ended_with(const std::expected<std::uint32_t, qos::run::Result> &started, const std::uint32_t exit_code)
{
	if (!started) {
		qos::runtime::println("  didn't start: {}", qos::runtime::describe(started.error()));
		return false;
	}
	const auto status = wait_for(*started);
	if (status.status != qos::run::Status::ENDED) {
		qos::runtime::println("  status {}", static_cast<std::uint32_t>(status.status));
		return false;
	}
	if (status.exit_code != exit_code) {
		qos::runtime::println("  exit code {}", status.exit_code);
	}
	return status.exit_code == exit_code;
}

std::string read_file(const std::string_view path)
{
	const auto size = fs::size(path);
	std::string text(size == fs::NO_SIZE ? 0 : size, '\0');
	const auto count = fs::read(path, 0, text);
	return count == fs::FAILED ? std::string{} : text.substr(0, count);
}

// An empty file at path (the streams' files must exist)
bool make_empty(const std::string_view path)
{
	fs::remove(path);
	return fs::create(path);
}

void check_refusals()
{
	const auto missing = qos::runtime::run("data/test/nosuch"sv, {}, qos::run::Sharing::ALLOWED);
	check("RUN of a missing file: NO_FILE", !missing && missing.error() == qos::run::Result::NO_FILE);
	const auto text = qos::runtime::run("etc/motd.txt"sv, {}, qos::run::Sharing::ALLOWED);
	check("RUN of a text file: NOT_EXECUTABLE", !text && text.error() == qos::run::Result::NOT_EXECUTABLE);
	std::uint32_t number = 0;
	qos::run::Request request{.path = "bin/echo", .path_length = 8, .arguments = nullptr, .arguments_length = 0,
		.in = nullptr, .in_length = 0, .out = nullptr, .out_length = 0, .err = nullptr, .err_length = 0,
		.sharing = static_cast<qos::run::Sharing>(7), .flags = 0, .clearance = qos::run::CALLERS_CLEARANCE,
		.terminal = qos::run::CALLERS_STREAMS};
	check("RUN with an unknown sharing: INVALID", qos::runtime::system_call(qos::syscall::RUN,
		reinterpret_cast<std::uintptr_t>(&request), reinterpret_cast<std::uintptr_t>(&number))
		== static_cast<std::uint32_t>(qos::run::Result::INVALID));
	request.sharing = qos::run::Sharing::ALLOWED;
	request.path = reinterpret_cast<const char *>(0x1000);	// not the program's memory
	check("RUN with a path outside the caller: INVALID", qos::runtime::system_call(qos::syscall::RUN,
		reinterpret_cast<std::uintptr_t>(&request), reinterpret_cast<std::uintptr_t>(&number))
		== static_cast<std::uint32_t>(qos::run::Result::INVALID));
	check("STATUS of a number nobody has: NO_PROGRAM",
		qos::runtime::status(0x7FFFFFFF).status == qos::run::Status::NO_PROGRAM);
}

// path's bytes into a new file at copy (not executable, as fs::create makes it)
bool copy_file(const std::string_view path, const std::string_view copy)
{
	const auto bytes = read_file(path);
	fs::remove(copy);
	return !bytes.empty() && fs::create(copy) && fs::write(copy, 0, bytes) == bytes.size();
}

// A program file with these bytes: how RUN refuses it
qos::run::Result refusal_of(const std::string_view bytes)
{
	fs::remove(COPY);
	if (!fs::create(COPY) || fs::write(COPY, 0, bytes) != bytes.size() || !fs::set_flags(COPY, fs::EXECUTABLE)) {
		return qos::run::Result::STARTED;
	}
	const auto refused = qos::runtime::run(COPY, {}, qos::run::Sharing::ALLOWED);
	fs::remove(COPY);
	return refused ? qos::run::Result::STARTED : refused.error();
}

// Copies of bin/echo whose QOS note (qos/abi/program_note.h) or ELF header
// says something else
void check_identities()
{
	const auto echo = read_file("bin/echo"sv);
	const auto note = echo.find("\4\0\0\0\4\0\0\0\1\0\0\0QOS\0"sv);
	check("bin/echo has QOS's note", note != echo.npos);
	if (note == echo.npos) {
		return;
	}
	const auto owner = note + offsetof(qos::program_note::Note, owner);
	const auto system_calls = note + offsetof(qos::program_note::Note, system_calls);
	check("without QOS's note: NOT_FOR_QOS",
		refusal_of(std::string{echo}.replace(owner, 4, "???\0"sv)) == qos::run::Result::NOT_FOR_QOS);
	check("with other system calls: OTHER_SYSTEM_CALLS",
		refusal_of(std::string{echo}.replace(system_calls, 1, "\x40"sv)) == qos::run::Result::OTHER_SYSTEM_CALLS);
	check("with glibc's note: LINUX_PROGRAM",
		refusal_of(std::string{echo}.replace(owner, 8, "GNU\0\0\0\0\0"sv)) == qos::run::Result::LINUX_PROGRAM);
#if defined(__x86_64__)	// (the 64-bit image: a 32-bit x86 is the other one)
	check("for a 32-bit x86: OTHER_PROCESSOR",	// e_machine
		refusal_of(std::string{echo}.replace(18, 2, "\x03\0"sv)) == qos::run::Result::OTHER_PROCESSOR);
#else
	check("for an x86-64: OTHER_PROCESSOR",	// e_machine
		refusal_of(std::string{echo}.replace(18, 2, "\x3e\0"sv)) == qos::run::Result::OTHER_PROCESSOR);
#endif
}

void check_written_program()
{
	check("a copy of bin/echo written", copy_file("bin/echo"sv, COPY));
	const auto refused = qos::runtime::run(COPY, {}, qos::run::Sharing::ALLOWED);
	check("RUN of the copy: NOT_EXECUTABLE", !refused && refused.error() == qos::run::Result::NOT_EXECUTABLE);
	check("fs::set_flags makes it executable", fs::set_flags(COPY, fs::EXECUTABLE));
	check("the copy runs and ends with 0", ended_with(start(COPY, {"copied"sv}, {.out = OUTPUT}), 0));
	check("fs::set_flags refuses an unknown flag", !fs::set_flags(COPY, 1u << 5));
	fs::remove(COPY);
}

// Run by a program of clearances 0 to 2: "runtest user" as 1000, and a copy
// (fork) and a program started by it have the same; else refused
void check_user()
{
	const qos::runtime::User other{1000, 1001, {5, 6, 7}};
	const std::array<std::string_view, 1> arguments{"user"sv};
	const auto started = qos::runtime::run_as(other, "data/test/runtest"sv, arguments, qos::run::Sharing::ALLOWED);
	if (qos::runtime::clearance() > programs::CLEARANCE_DAEMONS) {
		check("run_as from this clearance: INVALID", !started && started.error() == qos::run::Result::INVALID);
		return;
	}
	check("run_as: it, a copy and what that starts are that user", ended_with(started, 0));
	const auto nobody = qos::runtime::run_as({qos::run::NO_ID, 0, {}}, "bin/echo"sv, {}, qos::run::Sharing::ALLOWED);
	check("run_as uid NO_ID: INVALID", !nobody && nobody.error() == qos::run::Result::INVALID);
	check("this program's own user is still 0", getuid() == 0 && getgid() == 0 && getgroups(0, nullptr) == 0);
}

bool is_other_user()
{
	std::array<gid_t, 3> groups{};
	return getuid() == 1000 && getgid() == 1001 && getgroups(3, groups.data()) == 3 && groups == std::array<gid_t, 3>{5, 6, 7}
		&& getgroups(2, groups.data()) == -1 && setuid(0) == -1 && setuid(1000) == 0;
}

int user_program(const bool starts_more)
{
	if (!is_other_user()) {
		return 1;
	}
	if (!starts_more) {
		return 0;
	}
	const auto copy = fork();
	if (copy == 0) {
		_exit(is_other_user() && ended_with(start("data/test/runtest"sv, {"user"sv, "last"sv}), 0) ? 0 : 2);
	}
	int status = 0;
	return copy > 0 && waitpid(copy, &status, 0) == copy && status == 0 ? 0 : 3;
}

int test()
{
	check_refusals();
	check_user();
	check("bin/ls of a missing name ends with 1", ended_with(start("bin/ls"sv, {"nosuch"sv}), 1));
	check("an empty output file", make_empty(OUTPUT));
	check("bin/echo into a named file ends with 0",
		ended_with(start("bin/echo"sv, {"named"sv}, {.out = OUTPUT}), 0));
	check("the named file holds its line", read_file(OUTPUT) == "named\n");
	check("an empty output file again", make_empty(OUTPUT));
	check("a writer and its child end with 0", ended_with(start("data/test/runtest"sv, {"writer"sv}, {.out = OUTPUT}), 0));
	const auto shared = read_file(OUTPUT);
	check("the shared file holds the three lines in order", shared == "first\nchild\nlast\n");
	if (shared != "first\nchild\nlast\n") {
		qos::runtime::println("  it holds: {:?}", shared);
	}
	check_written_program();
	check_identities();
	fs::remove(OUTPUT);
	qos::runtime::println("runtest: {} failed", failures);
	return failures;
}

// Its OUT is a file: a line, a child that writes into the same OUT, a line
int writer()
{
	qos::runtime::println("first");
	const bool child_ended = ended_with(start("bin/echo"sv, {"child"sv}), 0);
	qos::runtime::println("last");
	return child_ended ? 0 : 1;
}

} // namespace runtest::detail

int main()
{
	const auto arguments = qos::runtime::arguments();
	if (arguments.size() > 0 && arguments[0] == "user") {
		return runtest::detail::user_program(arguments.size() == 1);
	}
	return arguments.size() > 0 && arguments[0] == "writer" ? runtest::detail::writer() : runtest::detail::test();
}
