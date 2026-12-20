// linux [--trace[=WHICH]] FILE [ARGUMENT...]: runs a Linux program of this program's width
// (Docs/LinuxPrograms.md). The program gets a place in this program's
// address space (elf_file.h), a stack as Linux makes it (initial_stack.h)
// with the address of the entry point for its system calls
// (system_calls.h), and takes over: its exit is this program's. Exits with
// 126 if FILE can't be run, 127 if there is no such file. --trace (or
// LINUX_TRACE=WHICH in the environment) traces its system calls (tracing.h).
#include "execution.h"
#include "files.h"
#include "memory.h"
#include "threads.h"
#include "tracing.h"

#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

extern "C" char **environ;	// the C library's

int main(int argc, char **argv)
{
	using namespace std::literals;
	int first = 1;	// the Linux program's file
	std::string_view trace;
	bool is_traced = false;
	if (argc > 1 && std::string_view{argv[1]}.starts_with("--trace"sv)) {
		const std::string_view option{argv[1]};
		if (option != "--trace"sv && !option.starts_with("--trace="sv)) {
			qos::runtime::println(qos::runtime::stream::err(), "linux: unknown option {}", option);
			return 2;
		}
		trace = option.size() > "--trace="sv.size() ? option.substr("--trace="sv.size()) : ""sv;
		is_traced = true;
		first = 2;
	} else if (const char *variable = std::getenv("LINUX_TRACE"); variable != nullptr) {
		trace = variable;
		is_traced = true;
	}
	if (argc <= first) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: linux [--trace[=all|failed|NUMBER,...]] FILE [ARGUMENT...]");
		return 2;
	}
	if (is_traced && !linux_layer::tracing::start(trace)) {
		qos::runtime::println(qos::runtime::stream::err(), "linux: what to trace? all, failed or call numbers (9,10,11), not {}", trace);
		return 2;
	}
	std::signal(SIGPIPE, SIG_IGN);	// what the Linux program does with it counts (files.cpp)
	std::vector<std::string> environment;
	for (char **variable = environ; variable != nullptr && *variable != nullptr; ++variable) {
		environment.emplace_back(*variable);
	}
	linux_layer::files::take_working_directory();
	linux_layer::memory::place_shared_memory();
	linux_layer::threads::lock();	// as in a system call: the program's start lets it go
	const auto error = linux_layer::execution::run(linux_layer::files::place_of(argv[first]), {argv + first, argv + argc}, environment);
	// it doesn't come back, unless the file can't be run
	if (error == -ENOENT) {
		qos::runtime::println(qos::runtime::stream::err(), "linux: {}: no such file", argv[first]);
		return 127;
	}
	if (error != -EINVAL) {	// that one is reported already
		qos::runtime::println(qos::runtime::stream::err(), "linux: {}: can't be run (error {})", argv[first], -error);
	}
	return 126;
}
