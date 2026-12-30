// The Linux system calls that make copies of the program and wait for them:
// fork, vfork, clone, clone3 (not for threads), waitpid, kill
#pragma once

#include "system_calls.h"

#include <cstdint>

namespace linux_layer::children {

// fork and vfork (the original doesn't wait for the copy's exec: they share
// no memory)
std::int32_t copy(const system_calls::Registers &registers);

// clone with flags: a thread with CLONE_THREAD (threads.h); else a process:
// CLONE_VM only with CLONE_VFORK (as glibc's posix_spawn and system: the
// copy has the memory, but what it writes the original doesn't see, so not
// why its exec failed). stack: where the copy goes on, 0: on its copy of
// this one. tls: a thread's base (CLONE_SETTLS).
std::int32_t clone(const system_calls::Registers &registers, std::uint64_t flags, std::uintptr_t stack, std::int32_t *original_id,
	std::int32_t *copy_id, std::uintptr_t tls);

// What the entry of the system calls leaves on the stack: (in 64-bit the
// registers a function keeps,) the registers, and the address to go back to
// (system_calls.cpp)
struct Frame {
#if defined(__x86_64__)
	system_calls::CalleeSaved saved;
#endif
	system_calls::Registers registers;
	std::uintptr_t back_to;
};

// The whole frame of the system call whose Registers registers are (those
// the entry left on the stack, not a copy)
const Frame &frame_of(const system_calls::Registers &registers);

// Go on from the system call of frame, with 0 as its result, on the stack
// that ends at top (a copy, a thread)
[[noreturn]] void go_on(const Frame &frame, std::uintptr_t top);

// The base CLONE_SETTLS gives a thread: thread_area itself in a 64-bit
// program, the base of the struct user_desc it points to in a 32-bit one
// (clone and clone3 alike)
std::uintptr_t thread_base_of(std::uint64_t flags, std::uintptr_t thread_area);

// Linux's struct clone_args (its first eight fields)
struct CloneArguments {
	std::uint64_t flags, process_descriptor, copy_id, original_id, exit_signal, stack, stack_size, thread_area;
};
std::int32_t clone3(const system_calls::Registers &registers, const CloneArguments &arguments, std::uint32_t size);

std::int32_t wait_for(std::int32_t program, std::int32_t *status, std::uint32_t options);	// wait4

// Whether a copy has ended since the last look, and the program has a
// handler for SIGCHLD: then it is queued (once for each) for a thread that
// doesn't block it (threads::receiver_of), whose wait (poll, epoll_wait,
// select) then ends with EINTR (threads::has_deliverable), as on Linux.
// Without a handler it is dropped (SIG_DFL and SIG_IGN do nothing with it).
// The lock held.
bool note_ended();

// Whether copies whose end is still to be noted run: waits look every
// LOOK_MILLISECONDS then (QOS tells nobody of a program's end)
bool has_running();
constexpr std::int32_t LOOK_MILLISECONDS = 10;

// rt_sigsuspend: until a copy ends, whose SIGCHLD the program's handler then
// gets (once for each); the only signal that can come
std::int32_t wait_for_signal();

// kill, tkill, tgkill. QOS has no signals: the program itself has its
// handler called, else ends as if by the signal, or goes on if that is what
// the signal does by itself; another one it started is ended by any other
// than 0.
std::int32_t send_signal(std::int32_t program, std::uint32_t signal);

// What a signal without a handler does: the program ends as if by it, or
// (SIGCHLD, ...) nothing
void act_by_default(std::uint32_t signal);

} // namespace linux_layer::children
