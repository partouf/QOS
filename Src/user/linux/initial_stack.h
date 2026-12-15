// The stack a Linux program starts with
#pragma once

#include "elf_file.h"

#include <span>

namespace linux_layer::initial_stack {

// Start the program: on this program's stack, below what is in use, what
// Linux's execve puts there (argc, argv, the environment and the auxiliary
// vector, with the entry point for system calls as AT_SYSINFO), then its
// entry point. It ends through its exit call.
[[noreturn]] void enter(const elf_file::Image &image, std::span<char *const> arguments);

} // namespace linux_layer::initial_stack
