#pragma once
// Threads in programs (Docs/Threads.md), QKernel's side of its module
// threads (qos/modules/threads.h; Src/cpp/kernel/threads.cpp). A thread is
// another flow of control of a program, in its address space: it runs as
// a task on a shared core (qos/kernel/tasks.h) or as the work of a core of
// its own (cpu::run_on), so its stacks, saved registers and x87 state are
// the task's or that core's; what the program's threads share (space,
// heap, limits, libraries) stays in the program::Program.
//
// start() asks on the caller's core and hands the placement to the boot
// processor (forwarded_calls::call), which allocates and starts.
#include "qos/qos.h"
#include "qos/kernel/program.h"
#include "qos/modules/threads.h"

#include <cstdint>

namespace qos::threads {

constexpr std::uint32_t MAX_THREADS = 64;	// in all, every program's together

enum class State : std::uint8_t {
	FREE,		// the slot is unused (zero: the table starts out so)
	STARTING,	// the boot processor is placing it
	RUNNING,	// handed to its core (it may not have begun yet)
	ENDED,		// it ended: exit_value is set, until join() or its program's end frees the slot
};

// A thread's own state. All zero is a free slot, so the table is in .bss.
struct Thread {
	State state;		// changed under the table's lock (ENDED by its core, atomically)
	std::uint32_t id;	// 1, 2, ... in start order, never reused; 0 in a free slot
	program::Program *program;	// whose thread it is
	// What start() was given: entry(argument) in ring 3; ESP below user_stack_top
	std::uintptr_t entry;
	std::uintptr_t argument;
	std::uintptr_t user_stack_top;
	std::uint32_t cpu;	// the core it runs on
	std::uint32_t exit_value;	// once ENDED
};

// What a program asks for (threads::start's arguments)
struct Request {
	std::uintptr_t entry;
	std::uintptr_t argument;
	std::uintptr_t stack_top;
	::threads::Work work;
	::threads::SharedMemory shared_memory;
	::threads::IfUnmet if_unmet;
};

// Start a thread of the program running here, placed as request says (on
// its core: a module call); its id, or ::threads::FAILED
QOS_CALL std::uint32_t start(const Request &request);

// Wait for thread id of the program running here to end (resting), its
// exit value into exit_value, and free its slot; false if there is none,
// or the program is asked to end meanwhile
QOS_CALL bool join(std::uint32_t id, std::uint32_t &exit_value);

// The program's main thread ended: ask its other threads to end
// (Program::is_ending), wait until they have, and free their slots. On the
// main thread's core, before program::end.
QOS_CALL void end_all(program::Program &program);

// Register QKernel's module threads (qos/modules/threads.h)
QOS_CALL bool register_exports();

} // namespace qos::threads
