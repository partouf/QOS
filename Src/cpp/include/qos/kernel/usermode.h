#pragma once

// Running code in ring 3 (QKernel), entry/exit in Src/include/usermode.inc.
//
//   const auto code = qos::usermode::run(space, entry, user_stack_top);
//
// prepare(cpu) gives processor number cpu a kernel stack for ring 3 (system
// calls and exceptions from ring 3 run on it) and points its TSS at it; it
// allocates, so the boot processor calls it, before the program runs there.
// run() activates the program's address space on the processor that calls
// it, remembers where the kernel is and IRETs to
// entry in ring 3 (CS 0x1B, SS/DS/ES/FS 0x2B, GS and its base as given,
// interrupts disabled). The
// program ends with the EXIT system call, which makes run() return its
// exit code, after switching back to the kernel's address space. entry
// and the user stack must be in pages of space mapped with
// qos::paging::USER.

#include "qos/idt.h"
#include "qos/qos.h"
#include "qos/kernel/gdt.h"
#include "qos/kernel/paging.h"

#include <cstdint>

namespace qos::usermode {

// A kernel stack for ring 3 on processor number cpu (once); false if it
// can't be allocated
QOS_CALL bool prepare(std::uint32_t cpu);


// Where EXIT returns to on this processor, replaced by return_esp (for
// qos::tasks, switching programs on a shared core); the one before
QOS_CALL std::uintptr_t swap_return(std::uintptr_t return_esp);

// The running thread's GS and the base behind gdt::THREAD_DATA
// (SET_THREAD_BASE). QKernel itself uses neither, so they stay as they are
// in system calls, module calls and interrupts; qos::tasks keeps them when
// it switches. run() starts with what it is given.
struct ThreadData {
	std::uint32_t gs;
	std::uintptr_t base;	// in 64-bit code FS's, anywhere in the program's range (above 4GB too)
	// 64-bit only: GS's base, for a layer between the program and QOS
	// (bin/linux: its own stack for the Linux program's system calls);
	// Linux programs don't use GS. 0: none
	std::uintptr_t layer_base = 0;
};
constexpr ThreadData NO_THREAD_DATA{gdt::USER_DATA | gdt::RPL_USER, 0};
QOS_CALL ThreadData thread_data();
QOS_CALL void set_thread_data(ThreadData data);

// Run code in ring 3 on this processor until it calls EXIT, with GS and
// its base thread_data (NO_THREAD_DATA: none, not what ran here before);
// returns the exit code (or qos::syscall::ERROR if prepare() wasn't called
// for it)
QOS_CALL std::uint32_t run(paging::Space space, std::uintptr_t entry, std::uintptr_t user_stack_top,
	ThreadData thread_data);

// Which base SET_THREAD_BASE sets (its second argument)
enum class Base : std::uint32_t {
	THREAD = 0,	// the thread's storage: GS's in 32-bit code, FS's in 64-bit
	LAYER = 1,	// 64-bit only: GS's (ThreadData::layer_base)
};

// SET_THREAD_BASE: base for the running thread from now on (at once, if its
// GS holds the selector already) -> the selector for GS (0 in 64-bit code);
// syscall::ERROR for Base::LAYER in 32-bit code, or another which
QOS_CALL std::uint32_t set_thread_base(std::uintptr_t base, Base which);

// Is a ring 3 program running on this processor (that EXIT can return from)?
bool running();

// The running flow ended if its program is asked to end
// (program::Program::is_ending; the main thread with ending_code, another
// with ENDED_BY + SIGNAL_KILL) and the call came from ring 3 (cs, the
// caller's code segment: never in the middle of the kernel's or a
// module's own code); else nothing. At the start and end of each system
// call and module call, and on apic::END_VECTOR (an IPI that interrupted
// ring 3), on the program's own core.
QOS_CALL void end_if_asked(std::uint32_t cs);

// End the running flow: run() returns code. From EXIT and EXIT_THREAD,
// and from a call or a fault that ends the program (end_faulting, a refused
// module call).
[[noreturn]] QOS_CALL void exit(std::uint32_t code);

// The exit code of a program ended by something it did: 128 and the signal
// a Unix system would send (as a shell reports it)
constexpr std::uint32_t ENDED_BY = 128;
constexpr std::uint32_t SIGNAL_ILLEGAL = 4;	// SIGILL: #UD
constexpr std::uint32_t SIGNAL_ARITHMETIC = 8;	// SIGFPE: #DE, x87 and SSE errors
constexpr std::uint32_t SIGNAL_KILL = 9;	// SIGKILL: ended by its starter (the system call END)
constexpr std::uint32_t SIGNAL_SEGMENTATION = 11;	// SIGSEGV: #GP, #PF and the rest
constexpr std::uint32_t SIGNAL_SYSTEM_CALL = 31;	// SIGSYS: a module call its clearance may not make

// The exception hook (idt::ExceptionHooks::end): a fault in ring 3 ends
// the program running here with ENDED_BY + its signal, and the processor
// goes on (its next program); a fault in the kernel returns (the processor
// halts)
QOS_CALL void end_faulting(const idt::Frame &frame);

} // namespace qos::usermode
