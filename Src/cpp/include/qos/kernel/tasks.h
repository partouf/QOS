#pragma once
// Tasks: several programs on one shared core, switched cooperatively
// (QKernel, Src/cpp/kernel/processors/tasks.cpp; Docs/Cooperative.md). A shared core
// (cpu::share) runs serve_shared() for good: it picks the next task round
// robin and switches to it; a task runs until it yields (the system call
// YIELD) or its program ends. A core that isn't shared never comes here.
//
// Each task has its own base stack (where its program's enter_user frame
// lives) and its own kernel stack for system calls from ring 3 (the TSS's
// esp0), so it can be suspended in the middle of a system call. A switch
// saves and restores, per task: the callee-saved registers, ESP and
// EFLAGS, CR3 (its program's address space), where EXIT returns to
// (usermode), the running program (program::current) and thread
// (threads::current_id), its GS with its base (usermode::thread_data), its
// alarm (program_alarm) and the x87, SSE and AVX registers (qos::fpu).
#include "qos/qos.h"
#include "qos/kernel/cpu.h"

#include <cstdint>

namespace qos::tasks {

namespace detail {
struct Task;	// a task of a shared core (Src/cpp/kernel/processors/tasks.cpp)
}

// Memory for the tasks of a core about to be shared (cpu::share); false if
// there is none
QOS_CALL bool prepare_shared(cpu::Cpu &core);

// The scheduler of a shared core (a cpu::WorkFunction: cpu::share hands it
// to the AP, argument its Cpu); returns once cpu::unshare was asked for and
// its last task has ended
QOS_CALL void serve_shared(void *core);

// Add function(argument) as a new task on the shared core (it starts at the
// core's next switch: a yield there, or now if the core is idle); false if
// there is no memory for it or no stacks (a shared core holds as many tasks
// as the kernel heap allows). On the BSP.
QOS_CALL bool add(cpu::Cpu &core, cpu::WorkFunction function, void *argument);

// Free the stacks of tasks that ended (on the BSP: memory is freed there;
// programs::run calls it, as it frees the memory of programs that ended)
QOS_CALL void free_ended();

// Tasks on the shared core (running, waiting to run or just added)
QOS_CALL std::uint32_t count(const cpu::Cpu &core);

// Give this core to its next task, if it is shared and has another; else
// nothing. Interrupts off. (The system call YIELD.)
QOS_CALL void yield();

// Wait about microseconds (at most 0.1 s) for something (a packet, a key,
// time): on a shared core with other tasks, give the core away and get no
// turn before that time is over (when every task there rests, the core naps
// until the first one's is); else apic::nap. Interrupts
// off, no lock held. (uptime::nap for modules, YIELD with a time for
// programs.)
QOS_CALL void rest(std::uint32_t microseconds);

// Waiting until another flow says so (threads::join, a program's end
// waiting for its threads), without looking every so often.
//
//   tasks::Waiter waiter;
//   {
//       const SpinLock::Hold hold{lock};	// the lock of what is waited for
//       if (is_done) { ... }
//       tasks::prepare(waiter);
//       registered = &waiter;		// where the waking side finds it
//   }
//   tasks::wait(waiter);			// then look again, under the lock
//
//   // the waking side, under the same lock:
//   if (registered != nullptr) { tasks::wake(*registered); registered = nullptr; }
//
// A task on a shared core that waits is BLOCKED: the scheduler skips it
// and runs the others (it never halts for a task; it halts only when none
// of its tasks can run, and wake()'s IPI ends that). A core that runs one
// flow alone (a program or thread on a core of its own) halts until the
// IPI. wake() before wait() makes wait() return at once. The waiter lives
// on the waiting flow's stack: the waking side forgets it under the lock,
// and the waiting side doesn't leave while it is registered.
struct Waiter {
	std::uint32_t cpu;	// the core it waits on
	detail::Task *task;	// its task there; nullptr: the core waits as a whole
	bool woken;		// under that core's cpu::Cpu::wait_lock
};

// Fill in waiter for the flow that calls it (not woken yet); before it is
// made known to the waking side. Not on the boot processor.
QOS_CALL void prepare(Waiter &waiter);

// Until wake(waiter) (at once if that came already). Interrupts off, no
// lock held.
QOS_CALL void wait(Waiter &waiter);

// The same for at most microseconds: true if woken, false if the time ran
// out first (then the waking side may still wake it: the caller takes it
// back under its lock). It rests for the time left (tasks::rest, at most
// 0.1 s at a time: a shared core runs the others; a core alone naps), and
// wake() ends the rest: on a core alone its IPI, on a shared one the task
// is due at once.
QOS_CALL bool wait_for(Waiter &waiter, std::uint32_t microseconds);

// Wake the flow that waits (or will wait) on waiter; from any core
QOS_CALL void wake(Waiter &waiter);

} // namespace qos::tasks
