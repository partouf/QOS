#pragma once

// For user programs (Src/user/): each thread's block of thread-local
// storage (thread_local, __thread; user.ld: .tdata and .tbss are its
// template), i386 variant II as gcc and clang reach it: GS's base is the
// thread pointer, which points at itself, and the variables lie just below
// it (gs:[negative offset]). crt0 makes the main thread's; whoever starts
// another thread makes one for it (libpthread does) and gives its thread
// pointer to threads::start, which starts the thread on it; a thread started
// without one can still use() it, first thing, before it touches a
// thread-local variable: errno and the C library's locks are found through
// one. A thread without one faults on its first.

#include <cstdint>

namespace qos::runtime::thread_storage {

// Bytes a block needs below top, with its alignment
[[nodiscard]] std::uint32_t size();

// A thread's block, made just below top (the top of its stack, say)
struct Block {
	std::uintptr_t thread_pointer;	// for use()
	std::uintptr_t low;		// its lowest byte: the thread's stack goes below it
};

// Fill the block below top: the template's variables (.tdata copied, .tbss
// zeroed) and the pointer to itself
[[nodiscard]] Block make(std::uintptr_t top);

// The calling thread's block from now on: GS's base (SET_THREAD_BASE) and
// GS. Nothing that refers to a thread-local variable may run between a
// thread's start and this.
void use(std::uintptr_t thread_pointer);

// The calling thread's thread pointer (what it gave use())
[[nodiscard]] std::uintptr_t current();

} // namespace qos::runtime::thread_storage
