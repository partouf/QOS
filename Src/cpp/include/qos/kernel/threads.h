#pragma once
// Threads in programs (Docs/Threads.md), QKernel's side of its module
// threads (qos/modules/threads.h; Src/cpp/kernel/processors/threads/). A thread is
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
#include "qos/kernel/tasks.h"
#include "qos/modules/events.h"
#include "qos/modules/threads.h"

#include <cstdint>
#include <optional>

namespace qos::threads {

enum class State : std::uint8_t {
	FREE,		// the slot is unused (zero: a new slot starts out so)
	STARTING,	// the boot processor is placing it
	RUNNING,	// handed to its core (it may not have begun yet)
	ENDED,		// it ended: exit_value is set, until join() or its program's end frees the slot
};

// A thread's own state. All zero is a free slot. The slots are a table that
// grows (qos/kernel/growing_table.h): no limit but the kernel heap.
struct Thread {
	State state;		// changed under the table's lock (ENDED by its core, atomically)
	std::uint32_t id;	// 1, 2, ... in start order, never reused; 0 in a free slot
	program::Program *program;	// whose thread it is
	// What start() was given: entry(argument) in ring 3; ESP below user_stack_top
	std::uintptr_t entry;
	std::uintptr_t argument;
	std::uintptr_t user_stack_top;
	std::uintptr_t thread_base;	// GS's base from its first instruction (0: none)
	std::uint32_t cpu;	// the core it runs on
	std::uint32_t exit_value;	// once ENDED
	tasks::Waiter *joiner;	// the join() waiting for it, nullptr if none
};

// What a program asks for (threads::start's arguments)
struct Request {
	std::uintptr_t entry;
	std::uintptr_t argument;
	std::uintptr_t stack_top;
	std::uintptr_t thread_base;
	::threads::Work work;
	::threads::SharedMemory shared_memory;
	::threads::IfUnmet if_unmet;
};

// Start a thread of the program running here, placed as request says (on
// its core: a module call); its id, or ::threads::FAILED
QOS_CALL std::uint32_t start(const Request &request);

// Wait for thread id of the program running here to end (tasks::wait:
// blocked on a shared core, halted on a core of its own), its exit value
// into exit_value, and free its slot; false if there is none, it is the
// calling thread itself, another join() waits for it already, or the
// program is asked to end meanwhile
QOS_CALL bool join(std::uint32_t id, std::uint32_t &exit_value);

// join() without waiting: false also if it hasn't ended
QOS_CALL bool try_join(std::uint32_t id, std::uint32_t &exit_value);

// For the flows of the program running here: wait while the word at
// address holds expected (timeout 0: no limit), and wake those that wait
// on address (::threads::wait_while, wake_waiting)
QOS_CALL ::threads::WaitResult wait_while(std::uintptr_t address, std::uint32_t expected,
	std::uint32_t timeout_microseconds);
QOS_CALL std::uint32_t wake_waiting(std::uintptr_t address, std::uint32_t count);
// Waits a module ends (::threads::prepare_wake, wait_for_wake, cancel_wake,
// wake): one slot per waiting flow, named by its program's number and its
// thread id (both never reused: a wake for a flow that ended finds nothing)
QOS_CALL bool prepare_wake(std::uint32_t mailbox = ::events::NONE);	// an event in mailbox wakes it too (events::prepare_wait)
QOS_CALL ::threads::WaitResult wait_for_wake(std::uint32_t timeout_microseconds);
QOS_CALL void cancel_wake();
QOS_CALL bool wake(std::uint32_t program_number, std::uint32_t thread);

// Ask every flow of the program to end (END, a thread's EXIT, or its main
// thread ended): Program::is_ending set, with exit_code for the main thread
// (the first to ask decides), so no thread starts after this; its join()s and
// wait_while()s woken (they give up); an apic::END_VECTOR IPI to each
// running thread's core (in ring 3 it ends at once, in a call on its way
// out). The main thread's core is the caller's to reach (programs::end
// sends it the same IPI).
QOS_CALL void ask_to_end(program::Program &program, std::uint32_t exit_code);

// The program's main thread ended: ask its other threads to end
// (Program::is_ending, an apic::END_VECTOR IPI to each one's core for a
// thread in ring 3; join()s and wait_while()s give up), wait until they have (tasks::wait,
// woken by each thread's end), and free their slots. On the main thread's
// core, before program::end.
QOS_CALL void end_all(program::Program &program);

// Every flow that prepared for mailbox woken: an event came in
// (qos::events, under its tables' lock; also from interrupt handlers)
QOS_CALL void wake_for_mailbox(std::uint32_t mailbox);

// The id of the thread running on this core, ::threads::MAIN if none
// (a program's first thread)
QOS_CALL std::uint32_t current_id();

// Whether program has a thread besides its main one that hasn't ended
QOS_CALL bool has_threads(const program::Program &program);

// The started thread with this index (0, 1, ...) of the program with that
// number, not STARTING or FREE; nullopt past the last. Under the table's
// lock, copied out: the slot may change afterwards.
struct Seen {
	std::uint32_t id;
	std::uint32_t cpu;
	State state;
};
QOS_CALL std::optional<Seen> seen(std::uint32_t program_number, std::uint32_t index);

// The thread running on this core, replaced by thread (for qos::tasks,
// switching tasks on a shared core, as program::swap_running); the one
// before
QOS_CALL Thread *swap_running(Thread *thread);

// Register QKernel's module threads (qos/modules/threads.h)
QOS_CALL bool register_exports();

} // namespace qos::threads
