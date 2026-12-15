// The stack a Linux program starts with
#pragma once

#include "elf_file.h"

#include <span>
#include <string>

namespace linux_layer::initial_stack {

// Start the program: on this program's stack, below what main() uses, what
// Linux's execve puts there (argc, argv, the environment and the auxiliary
// vector, with the entry point for system calls as AT_SYSINFO), then its
// entry point. It ends through its exit call, or another takes its place
// (execution.h): then again from the same place on the stack, whatever is
// below it. The strings must stay where they are.
[[noreturn]] void enter(const elf_file::Image &image, const std::string &path, std::span<const std::string> arguments,
	std::span<const std::string> environment);

} // namespace linux_layer::initial_stack
