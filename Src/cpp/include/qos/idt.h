#pragma once

// Protected mode IDT: one 32bit interrupt gate per CPU exception (0..31).
// Every exception prints its vector, name, error code and CS:EIP and halts.
//
// The gates point at the stubs in Src/include/idt.inc, which push the
// vector (and a dummy error code where the CPU pushes none), reload DS/ES
// and call isr_handler with a pointer to the stack frame.
//
// Notes:
// - Only 32 gates are installed; an INT above 31 hits the IDT limit and
//   shows up as #GP.
// - The PIC still maps IRQ 0..7 to vectors 8..15 (BIOS default), which
//   collide with the exceptions. Remap the PIC before STI.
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

// Build the gates and load the IDT register
QOS_CALL void init();

} // namespace qos::idt

// Called by ISR_COMMON (idt.inc) with the frame; prints and halts
QOS_C_CALL __attribute__((noreturn)) void isr_handler(const qos::idt::Frame *frame);
