#pragma once
// Threads in programs (Docs/Threads.md), QKernel's side of its module
// threads (qos/modules/threads.h). A thread is a flow of control of a
// program: what a task keeps (qos/kernel/tasks.h) for each one, while
// what they share (the address space, heap, limits, libraries) stays in
// the program::Program. Nothing starts one yet.
#include "qos/qos.h"
#include "qos/kernel/program.h"
#include "qos/kernel/stacks.h"
#include "qos/kernel/tasks.h"

#include <cstdint>

namespace qos::threads {

constexpr std::uint32_t MAX_THREADS = 64;	// in all, every program's together

enum class State : std::uint8_t {
	FREE,		// the slot is unused (zero: the table starts out so)
	STARTING,	// start() is setting it up
	READY,		// waits for its turn on its core
	RUNNING,
	WAITING,	// waits for something (another thread, a lock, time)
	ENDED,		// its function returned or it exited: its stacks wait to be freed
};

// A thread's own state. All zero is a free slot, so a table of them can be
// in .bss: no member has a default (program::Program has them, and its
// table needs .data).
struct Thread {
	State state;
	bool has_x87_state;	// x87 saved (else fninit when it starts)
	std::uint32_t id;	// 1, 2, ... in start order, never reused; 0 in a free slot
	program::Program *program;	// whose thread it is
	// What start() was given: entry(argument) in ring 3, ESP = user_stack_top
	std::uintptr_t entry;
	std::uintptr_t argument;
	std::uintptr_t user_stack_top;
	stacks::Stack base;	// where it runs in ring 0 (its enter_user frame)
	stacks::Stack kernel;	// system calls from ring 3 (TSS esp0)
	std::uint32_t esp;	// saved at a switch
	std::uint32_t return_esp;	// where its EXIT returns to (usermode's; 0: not in ring 3)
	std::uint32_t exit_value;	// once ENDED
	std::uint8_t x87[tasks::X87_STATE_BYTES];
};

// Register QKernel's module threads (qos/modules/threads.h)
QOS_CALL bool register_exports();

} // namespace qos::threads
