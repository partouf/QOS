#pragma once

// Which processor (core) runs this code: a table of the cores QKernel
// started (QKernel, Src/cpp/kernel/processors/cpu.cpp; Docs/SMP.md, milestone 2).
// Entry 0 is the boot processor (BSP); qos::smp adds one entry per
// application processor (AP) before waking it, and the AP marks itself
// running once it has found that the entry is its own (its APIC ID).
//
//   const auto *self = qos::cpu::current();	// nullptr before qos::smp ran
//   if (self != nullptr) {
//       ... self->number ...
//   }
//
// current() reads the core's number from its GDT (each has its own,
// gdt::processor_number) and looks it up in the table. Not from its local
// APIC's ID: every system and module call asks several times, and in a
// virtual machine each read of the APIC costs thousands of cycles.

#include "qos/qos.h"
#include "qos/spinlock.h"
#include "qos/kernel/gdt.h"
#include "qos/kernel/program_alarm.h"
#include "qos/kernel/stacks.h"
#include "qos/kernel/topology.h"
#include "qos/modules/programs.h"

#include <cstdint>

namespace qos::program {
struct Program;		// qos/kernel/program.h
}
namespace qos::tasks {
struct SharedCore;	// Src/cpp/kernel/processors/tasks.cpp
}
namespace qos::threads {
struct Thread;		// qos/kernel/threads.h
}

namespace qos::cpu {

// A local APIC's ID is 8 bits (more processors need x2APIC)
constexpr std::uint32_t APIC_IDS = 256;

enum class State : std::uint8_t {
	STARTING,	// woken, hasn't arrived yet
	RUNNING,	// arrived at its entry (the BSP: from the start)
	WRONG_ENTRY,	// arrived, but its APIC ID isn't the MADT's
	NOT_STARTED,	// didn't arrive in time
};

// Work for an AP (run_on): what it runs, with what
using WorkFunction = void (QOS_CALL *)(void *argument);

// Where an AP is with work; only read and written atomically
enum class WorkState : std::uint8_t {
	IDLE,		// free: waiting for work (hlt)
	CLAIMED,	// claim_idle() reserved it; no work yet
	ASSIGNED,	// run_on() gave it work: it runs it, then is IDLE again
};

// All that is kept per processor. The boot processor's is static, the
// others' come from the kernel heap as they are added: QKernel has no
// maximum of its own.
struct Cpu {
	std::uint32_t number;		// 0 = the BSP, then in starting order
	std::uint8_t apic_id;		// as the MADT lists it
	volatile State state;		// the core writes it itself, the BSP reads it
	std::uintptr_t stack_top;	// the stack it started on
	WorkState work_state;		// APs only
	bool shared;			// APs only: shared by programs that allow sharing (Docs/Cooperative.md)
	bool leaving;			// unshare(): takes no new tasks, not shared once the last has ended; the boot processor writes it, under wait_lock (stays set until share())
	std::uint64_t halted_cycles;	// TSC cycles spent in halt() (written by the core itself, atomically)
	std::uint64_t halted_since;	// the TSC when it halted, 0 while it runs (the same)
	topology::Place place;		// where it sits (siblings, caches, core type): read by the core itself as it starts
	WorkFunction work;
	void *work_argument;

	gdt::Table gdt;

	// qos::usermode's
	std::uintptr_t return_esp;	// where EXIT returns to (the kernel's ESP inside enter_user), 0 when no program runs here
	stacks::Stack kernel_stack;	// for system calls from ring 3
	std::uintptr_t thread_base;	// the running thread's (SET_THREAD_BASE), as in gdt's THREAD_DATA
	std::uintptr_t layer_base;	// 64-bit: the running thread's GS base (SET_THREAD_BASE's Base::LAYER), 0 for none

	// qos::program_alarm's: the running thread's, and whether the timer runs for it
	program_alarm::Alarm alarm;
	bool is_alarm_running;

	// qos::program's, under its running_lock
	program::Program *running_program;	// the one run() is running here, nullptr if none
	program::Program *counted_program;	// the one whose CPU time is counted here (running, not one act_for() stands in for)
	std::uint64_t counted_since;		// the TSC then
	std::uint64_t halted_then;		// and halted_cycles

	// qos::threads's
	threads::Thread *running_thread;	// nullptr for none (a program's first thread, or no program); only this core changes it

	// qos::tasks's
	SpinLock wait_lock;		// tasks::Waiter::woken of the flows that wait here (also on a core that isn't shared), and the tasks' states
	tasks::SharedCore *tasks;	// a shared core's, else nullptr
};

// Add the next core, in state (the first one added is the BSP); nullptr if
// there is no memory for it
QOS_CALL Cpu *add(std::uint8_t apic_id, std::uintptr_t stack_top, State state);

// The entry of the core that calls it; nullptr before qos::smp
QOS_CALL Cpu *current();

// The same, the boot processor's if it isn't known: before qos::smp only
// that one runs
QOS_CALL Cpu &here();

// Entries in use, and one of them (number < count(); 0, the BSP's, always)
QOS_CALL std::uint32_t count();
QOS_CALL Cpu &get(std::uint32_t number);

// Work on the APs (the kernel itself runs on the BSP). claim_idle() reserves
// an AP that runs and has no work (nullptr if there is none), run_on()
// hands it function(argument) and wakes it (an IPI on apic::WAKE_VECTOR);
// it runs it with interrupts off and is free again when it returns (and
// wakes the BSP with the same IPI, for a program start that waits for it: qos/kernel/forwarded_calls.h). The
// caller doesn't wait: whatever the work must report, it reports itself.
// release() gives back a claim that wasn't used.
//
//   auto *core = qos::cpu::claim_idle(false);
//   if (core != nullptr) {
//       qos::cpu::run_on(*core, function, &data);	// data must live until function is done with it
//   }
//
// sharing (Docs/Cooperative.md): only cores that aren't shared are claimed
// (OWN_CORE, ALLOWED); a shared core runs qos::tasks's scheduler
// and takes programs as tasks (programs::run does that first for ALLOWED
// and ONLY), so ONLY gets nullptr.
QOS_CALL Cpu *claim_idle(::programs::Sharing sharing);

// Claim that core as claim_idle() would (an AP that runs, isn't shared and
// has no work); false if it can't be
QOS_CALL bool claim(Cpu &core);

// Whether any AP could ever run a program with that sharing
QOS_CALL bool could_take(::programs::Sharing sharing);

// Make AP number cpu shared: it runs qos::tasks::serve_shared until
// unshare(); prints a line saying so. One that unshare() was asked for and
// that still has tasks stays shared. False for the BSP, a core that doesn't
// run or is busy, or one shared already. On the boot processor, as every
// task is added there: so none can be on its way to a core.
QOS_CALL bool share(std::uint32_t cpu);

// Shared core number cpu takes no new tasks, and is an ordinary core again
// as soon as its last one has ended (at once if it has none). False if it
// isn't shared, or no other core would stay shared (sh's programs run only
// on one). On the boot processor.
QOS_CALL bool unshare(std::uint32_t cpu);

// Whether core number cpu is shared and unshare() was asked for
QOS_CALL bool is_leaving(std::uint32_t cpu);

// Whether core takes new tasks: shared, and not leaving
QOS_CALL bool takes_tasks(const Cpu &core);

// Whether core number cpu is shared (false past the table)
QOS_CALL bool is_shared(std::uint32_t cpu);

// The TSC now (invariant on the machines QOS knows: the same rate on
// every core and in every power state)
QOS_CALL std::uint64_t read_tsc();

// sti; hlt; cli on this core, the cycles it was halted added to its
// halted_cycles: every idle wait halts through it, so how busy a core is
// (and how much a program ran) can be told (bin/tasklist). Interrupts off
// afterwards.
QOS_CALL void halt();

// halted_cycles of core number cpu (0 past the table)
QOS_CALL std::uint64_t halted_cycles(std::uint32_t cpu);

// The same with the halt it is in now, which may have lasted since the boot
QOS_CALL std::uint64_t halted_cycles_now(std::uint32_t cpu);

// APs that run (and so can take work)
QOS_CALL std::uint32_t ap_count();
QOS_CALL void run_on(Cpu &core, WorkFunction function, void *argument);
QOS_CALL void release(Cpu &core);

// An AP's life after it started (qos::smp's ap_main): wait for work with
// sti; hlt, run it, be free again, wait again
[[noreturn]] QOS_CALL void serve(Cpu &self);

// Run function(argument) on every running core and wait until all have:
// first on the calling core, then on the others through an IPI on
// apic::CALL_VECTOR, which interrupts whatever each one does, as long as
// it has interrupts on (idle in serve, a program in ring 3, a system call
// or module call that waits with interrupts allowed). Each runs it with
// interrupts off. One call at a time: a second caller waits for the
// first, with interrupts on (it must take the first's IPI). -> the number
// of cores that ran it; a core that doesn't within about a second is
// left out (it may still run it later: the function and its argument must
// stay valid). For setting up every core (the counters of the module
// perf), Linux's smp_call_function.
QOS_CALL std::uint32_t run_on_all(WorkFunction function, void *argument);

// The handler of apic::CALL_VECTOR (irq.cpp): runs the function, counts
// itself done, EOI
QOS_CALL void handle_call();

// Registers QKernel's module cpus (cpus_module.cpp, qos/modules/cpus.h)
QOS_CALL bool register_exports();

// One line per core: "CPU 0x01: APIC 0x01, stack top 0xE0005000, running,
// core 0x01 thread 0x00" (and ", P-core" or ", E-core" on a hybrid processor)
QOS_CALL void print_table();

// "  CPU 01" for the core that calls it, or nothing if it isn't known; the
// exception line ends with it (idt::set_exception_hooks)
QOS_CALL void print_current();

} // namespace qos::cpu
