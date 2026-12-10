#pragma once
// Tasks: several programs on one shared core, switched cooperatively
// (QKernel, Src/cpp/kernel/tasks.cpp; Docs/Cooperative.md). A shared core
// (cpu::share) runs serve_shared() for good: it picks the next task round
// robin and switches to it; a task runs until it yields (the system call
// YIELD) or its program ends. A core that isn't shared never comes here.
//
// Each task has its own base stack (where its program's enter_user frame
// lives) and its own kernel stack for system calls from ring 3 (the TSS's
// esp0), so it can be suspended in the middle of a system call. A switch
// saves and restores, per task: the callee-saved registers, ESP and
// EFLAGS, CR3 (its program's address space), where EXIT returns to
// (usermode), the running program (program::current) and the x87 state.
#include "qos/qos.h"
#include "qos/kernel/cpu.h"

#include <cstdint>

namespace qos::tasks {

constexpr std::uint32_t MAX_TASKS = 8;	// per shared core
constexpr std::uint32_t X87_STATE_BYTES = 108;	// what fnsave saves of a task's (or thread's) x87 state

// The scheduler of a shared core (a cpu::WorkFunction: cpu::share hands it
// to the AP, argument its Cpu); never returns
QOS_CALL void serve_shared(void *core);

// Add function(argument) as a new task on the shared core (it starts at the
// core's next switch: a yield there, or now if the core is idle); false if
// the core has MAX_TASKS or there are no stacks for it. On the BSP.
QOS_CALL bool add(cpu::Cpu &core, cpu::WorkFunction function, void *argument);

// Free the stacks of tasks that ended (on the BSP: memory is freed there;
// programs::run calls it, as it frees the memory of programs that ended)
QOS_CALL void free_ended();

// Tasks on the shared core (running, waiting to run or just added)
QOS_CALL std::uint32_t count(const cpu::Cpu &core);

// Give this core to its next task, if it is shared and has another; else
// nothing. Interrupts off. (The system call YIELD.)
QOS_CALL void yield();

// Wait about microseconds for something (a packet, a key, time): on a
// shared core with other tasks, give the core away and count as resting
// (when every task there rests, the core naps); else apic::nap. Interrupts
// off, no lock held. (uptime::nap for modules, YIELD with a time for
// programs.)
QOS_CALL void rest(std::uint32_t microseconds);

} // namespace qos::tasks
