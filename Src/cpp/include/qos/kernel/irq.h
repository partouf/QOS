#pragma once

// Hardware interrupts (QKernel, Src/cpp/kernel/interrupts/irq.cpp; entry stubs in
// Src/include/irq.inc). Every hardware interrupt vector arrives in
// irq_handler(vector, interrupted), which returns to the interrupted code
// (except END_VECTOR's, which may end the ring 3 program it interrupted, and
// ALARM_VECTOR's, which may let it go on elsewhere: program_alarm.h). See
// Docs/APIC.md for the vectors.
//
// The 8259 is masked, so on its vectors 0x20-0x2F only a spurious IRQ 7 /
// 15 can arrive, which is counted and ignored; a vector nobody handles
// prints a red "UNEXPECTED IRQ" line and halts.

#include "qos/qos.h"

#include <cstdint>

namespace qos::irq {

// What the CPU pushed, and takes back at the return
struct Interrupted {
	std::uintptr_t instruction, cs, flags;
	std::uintptr_t stack, ss;	// in 32-bit code only from ring 3
};

// Install the gates (after idt::init and pic::init)
QOS_CALL void init();

} // namespace qos::irq

// Called by IRQ_COMMON (irq.inc) with the vector and where it interrupted
QOS_C_CALL void irq_handler(std::uint32_t vector, qos::irq::Interrupted *interrupted);
