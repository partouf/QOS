#pragma once

// Protected mode IDT with all 256 vectors. init() installs one 32bit
// interrupt gate per CPU exception (0..31); every exception prints its
// vector, name, error code and CS:EIP and halts. Other gates are empty
// until set_gate() installs them: an INT to an empty (all zero, invalid
// type) gate raises #GP with error code vector * 8 + 2.
//
// The gates point at the stubs in Src/include/idt.inc, which push the
// vector (and a dummy error code where the CPU pushes none), reload DS/ES
// and call isr_handler with a pointer to the stack frame.
//
// Notes:
// - In stage 2 the 8259 PIC still maps IRQ 0..7 to vectors 8..15 (the BIOS
//   default), which collide with the exceptions; QKernel remaps it
//   (qos/kernel/pic.h) and takes IRQs through qos/kernel/irq.h.
// - A fault on the stack itself (bad SS/ESP) cannot be reported: the CPU
//   needs the stack to enter the handler. That ends in a triple fault
//   unless #DF gets its own task gate and TSS.

#include "qos/qos.h"

#include <cstdint>

namespace qos::idt {

// Stack frame built by the stub and the CPU, lowest address first
struct Frame {
	std::uint32_t vector;
	std::uint32_t error;	// 0 for exceptions without an error code
	std::uint32_t eip;
	std::uint32_t cs;
	std::uint32_t eflags;
};

// Build the exception gates and load the IDT register
QOS_CALL void init();

// Load the IDT register with the table init() built: for another processor,
// which shares the table (QKernel, Docs/SMP.md)
QOS_CALL void load();

// What QKernel adds to the exception line (stage 2 sets none; any may be
// null): take_screen before it (with several processors, the screen is
// shared), note at its end, after CS:EIP and CR2 (on which processor it
// happened), release_screen after it with what take_screen returned
struct ExceptionHooks {
	bool (QOS_CALL *take_screen)(const Frame &frame);
	void (QOS_CALL *note)();
	void (QOS_CALL *release_screen)(const Frame &frame, bool taken);
	// After the line: end what faulted if it can (QKernel: the program
	// running in ring 3, frame.cs's privilege 3), without returning; if it
	// returns (or there is none), the processor halts for good
	void (QOS_CALL *end)(const Frame &frame);
};
QOS_CALL void set_exception_hooks(const ExceptionHooks &hooks);

// Install a 32-bit interrupt gate (interrupts disabled on entry) for
// vector. dpl is the lowest privilege allowed to raise it with INT:
// 0 for exceptions and IRQs, 3 for system calls from ring 3.
QOS_CALL void set_gate(std::uint8_t vector, const void *handler, std::uint8_t dpl);

} // namespace qos::idt

// Called by ISR_COMMON (idt.inc) with the frame; prints and halts
QOS_C_CALL __attribute__((noreturn)) void isr_handler(const qos::idt::Frame *frame);
