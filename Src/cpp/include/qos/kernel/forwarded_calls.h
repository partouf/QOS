#pragma once
// System calls carried out on the boot processor (Src/cpp/kernel/forwarded_calls.cpp,
// Docs/StartingPrograms.md): a program's INT 0x80 on its AP is handed over
// to the boot processor, which does the kernel's work, and the AP rests
// until the answer comes (on a shared core the other programs run
// meanwhile). The calls that act on the caller's own core stay there
// (stays_on_caller).
//
// A call goes into a slot (number, EBX, ECX, EDX, the calling program)
// and the boot processor is woken (an IPI on apic::WAKE_VECTOR). Wherever
// the boot processor waits, it serves them (serve_until: waiting for a
// free processor while starting a program at boot, and after the boot for
// good, serve_forever): every waiting slot is carried out with
// the caller's address space active and the caller as program::current()
// (program::act_for), so the calls check and read its pointers as before;
// then the AP is woken in turn. One call at a time, in slot order.
// Waking takes far longer than most calls do, so before they halt both look
// on for a while (20 us the AP, 50 us after a call the boot processor), and
// the IPIs are only sent to a side that has stopped looking.

#include "qos/qos.h"
#include "qos/abi/syscall.h"

#include <cstdint>

namespace qos::syscall {

// Carry out call number here, with its arguments (syscall.cpp; the frame's
// syscall::argument 0, 1, 2): the result for EAX (RAX)
QOS_CALL std::uintptr_t carry_out(std::uintptr_t number, std::uintptr_t first, std::uintptr_t second, std::uintptr_t third);

// Whether call number runs on the caller's core: EXIT, YIELD, EVENT_WAIT
// (they end the program there or wait), PROGRAM and CLOCK (they only
// read), ... (syscall.h); COPY_PROGRAM reads the caller's GS there and
// hands the copy over itself (call())
QOS_CALL bool stays_on_caller(std::uint32_t number);

#if defined(__x86_64__)
// This core's SYSCALL instruction (EFER.SCE, STAR, LSTAR, FMASK and
// KERNEL_GS_BASE = tss, its TSS: Src/include/syscall.inc): Linux
// programs' system calls, which go on as an INT 0x80 does. Each core, once
// it has its GDT.
QOS_CALL void prepare_core(std::uintptr_t tss);
#endif

} // namespace qos::syscall

namespace qos::forwarded_calls {

// On an AP, for the running program: hand frame's call to the boot
// processor and rest until it is done; its result in frame.eax
QOS_CALL void forward(syscall::Frame &frame);

// Kernel work a program asks for in a module call that must be done on the
// boot processor (it allocates, as starting a thread does)
using Work = std::uint32_t (QOS_CALL *)(void *argument);

// On an AP, for the running program: carry out work(argument) on the boot
// processor as a forwarded system call is (the caller's space active, the
// caller as program::current()) and rest until it is done; work's result.
// argument must stay valid until then (the caller's kernel stack is
// fine: the kernel area is in every space). On the boot processor, or with
// no program running here: at once.
QOS_CALL std::uint32_t call(Work work, void *argument);

// On the boot processor: until is_done(argument), halt until a call is
// handed over or an interrupt comes, carry out the calls waiting, and ask
// again. is_done is asked with interrupts off, so an IPI that comes after
// it still wakes the halt (an AP that became free wakes the boot
// processor so too). Interrupts as they were when it returns.
QOS_CALL void serve_until(bool (*is_done)(void *argument), void *argument);

// The same for good: the boot processor after the boot
[[noreturn]] QOS_CALL void serve_forever();

} // namespace qos::forwarded_calls
