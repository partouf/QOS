#pragma once

// Hardware interrupts (QKernel, Src/cpp/kernel/irq.cpp; entry stubs in
// Src/include/irq.inc). Every hardware interrupt vector arrives in
// irq_handler(vector, cs), which returns to the interrupted code (except
// END_VECTOR's, which may end the ring 3 program it interrupted). See
// Docs/APIC.md for the vectors.
//
// So far (milestone 2) only the 8259's vectors 0x20-0x2F are installed: the
// 8259 is masked, so only a spurious IRQ 7 / 15 can arrive, which is
// counted and ignored; anything else on those vectors prints a red
// "UNEXPECTED IRQ" line and halts. Interrupts are still off (IF = 0).

#include "qos/qos.h"

#include <cstdint>

namespace qos::irq {

// Install the gates (after idt::init and pic::init)
QOS_CALL void init();

} // namespace qos::irq

// Called by IRQ_COMMON (irq.inc) with the vector and the interrupted code's CS
QOS_C_CALL void irq_handler(std::uint32_t vector, std::uint32_t cs);
