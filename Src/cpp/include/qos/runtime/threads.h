#pragma once
// For user programs (Src/user/): starting a thread of this program (the
// module threads, qos/modules/threads.h) with C++'s own types: the entry a
// function, the placement the module's enums, no result to compare with
// FAILED. In Src/user/runtime/threads.cpp.
//
//   void work(void *argument) { ... }	// returning ends the thread with 0
//   const auto stack_top = threads::allocate_stack(65536);	// 0: none
//   const auto block = qos::runtime::thread_storage::make(stack_top);
//   const auto thread = qos::runtime::threads::start(&work, &data, block,
//       {.work = threads::Work::LIGHT});
//   if (!thread) { ... }	// it didn't start
//
// Joining, exiting and the stacks stay the module's own calls
// (threads::join, threads::exit, threads::allocate_stack, release_stack):
// their types are plain already.

#include "qos/modules/threads.h"
#include "qos/runtime/thread_storage.h"

#include <cstdint>
#include <optional>

namespace qos::runtime::threads {

// What a thread runs: entry(argument); returning ends the thread with 0
using Entry = void (*)(void *);

// Where it runs (qos/modules/threads.h). By default as libpthread's: a
// core of its own if one is free, else beside other work.
struct Placement {
	::threads::Work work = ::threads::Work::HEAVY;
	::threads::SharedMemory shared_memory = ::threads::SharedMemory::RARELY;
	::threads::IfUnmet if_unmet = ::threads::IfUnmet::START_ANYWAY;
};

// A thread that runs entry(argument) on the stack below stack_top (16-byte
// aligned), with thread_pointer as its block of thread-local storage from
// its first instruction (0: none); its id, or nothing if it didn't start
// (argument nullptr, no memory for it, no core as placement asks)
[[nodiscard]] std::optional<std::uint32_t> start(Entry entry, void *argument, std::uintptr_t stack_top,
	std::uintptr_t thread_pointer, const Placement &placement = {});

// The same with block (thread_storage::make at the top of its stack): the
// thread uses it, and its stack begins below it
[[nodiscard]] std::optional<std::uint32_t> start(Entry entry, void *argument, const thread_storage::Block &block,
	const Placement &placement = {});

// End the calling thread with exit_value, what threads::join gives (the
// system call EXIT_THREAD); in the main thread, the program.
// qos::runtime::exit ends the program from any thread.
[[noreturn]] void exit_thread(std::uint32_t exit_value);

} // namespace qos::runtime::threads
