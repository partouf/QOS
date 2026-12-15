// The Linux system calls that make copies of the program and wait for them:
// fork, vfork, clone, clone3 (not for threads), waitpid, kill
#pragma once

#include "system_calls.h"

#include <cstdint>

namespace linux_layer::children {

// fork and vfork (the original doesn't wait for the copy's exec: they share
// no memory)
std::int32_t copy(const system_calls::Registers &registers);

// clone with flags, for a process: CLONE_VM only with CLONE_VFORK (as glibc's
// posix_spawn and system: the copy has the memory, but what it writes the
// original doesn't see, so not why its exec failed); threads are ENOSYS.
// stack: where the copy goes on, 0: on its copy of this one.
std::int32_t clone(const system_calls::Registers &registers, std::uint64_t flags, std::uintptr_t stack, std::int32_t *original_id,
	std::int32_t *copy_id);

// Linux's struct clone_args (its first eight fields)
struct CloneArguments {
	std::uint64_t flags, process_descriptor, copy_id, original_id, exit_signal, stack, stack_size, thread_area;
};
std::int32_t clone3(const system_calls::Registers &registers, const CloneArguments &arguments, std::uint32_t size);

std::int32_t wait_for(std::int32_t program, std::int32_t *status, std::uint32_t options);	// wait4

// rt_sigsuspend: until a copy ends, whose SIGCHLD the program's handler then
// gets (once for each); the only signal that can come
std::int32_t wait_for_signal();

// kill, tkill, tgkill. QOS has no signals: the program itself has its
// handler called, else ends as if by the signal, or goes on if that is what
// the signal does by itself; another one it started is ended by any other
// than 0.
std::int32_t send_signal(std::int32_t program, std::uint32_t signal);

} // namespace linux_layer::children
