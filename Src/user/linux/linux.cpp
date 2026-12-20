// linux FILE [ARGUMENT...]: runs a Linux program of this program's width
// (Docs/LinuxPrograms.md). The program gets a place in this program's
// address space (elf_file.h), a stack as Linux makes it (initial_stack.h)
// with the address of the entry point for its system calls
// (system_calls.h), and takes over: its exit is this program's. Exits with
// 126 if FILE can't be run, 127 if there is no such file.
#include "execution.h"
#include "files.h"
#include "memory.h"
#include "threads.h"

#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <cerrno>
#include <csignal>
#include <string>
#include <vector>

extern "C" char **environ;	// the C library's

int main(int argc, char **argv)
{
	using namespace std::literals;
	if (argc < 2) {
		qos::runtime::println(qos::runtime::stream::err(), "usage: linux FILE [ARGUMENT...]");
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
	const auto error = linux_layer::execution::run(linux_layer::files::place_of(argv[1]), {argv + 1, argv + argc}, environment);
	// it doesn't come back, unless the file can't be run
	if (error == -ENOENT) {
		qos::runtime::println(qos::runtime::stream::err(), "linux: {}: no such file", argv[1]);
		return 127;
	}
	if (error != -EINVAL) {	// that one is reported already
		qos::runtime::println(qos::runtime::stream::err(), "linux: {}: can't be run (error {})", argv[1], -error);
	}
	return 126;
}
