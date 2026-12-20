#pragma once

// The two 8259 PICs (QKernel, Src/cpp/kernel/interrupts/pic.cpp). QOS takes hardware
// interrupts through the APIC (Docs/APIC.md), so the 8259 is only moved out
// of the way: init() remaps it so IRQ 0-7 land on vectors 0x20-0x27 and
// IRQ 8-15 on 0x28-0x2F (the BIOS mapping put IRQ 0-7 on 8-15, on top of
// CPU exceptions) and masks every input. A masked 8259 can still deliver a
// spurious IRQ 7 or 15 (the request went away before the CPU acknowledged
// it, so the 8259 answers with its lowest-priority input without marking it
// in service); is_spurious() tells those from real ones.
//
// Stage 2 needs the BIOS mapping (bios_interrupt); QKernel doesn't call
// the BIOS, so remapping in QKernel is safe.

#include "qos/qos.h"

#include <cstdint>

namespace qos::pic {

constexpr std::uint8_t MASTER_VECTOR = 0x20;	// IRQ 0-7
constexpr std::uint8_t SLAVE_VECTOR = 0x28;	// IRQ 8-15
constexpr std::uint8_t VECTORS = 16;

// Remap and mask everything
QOS_CALL void init();

// The two mask registers (IMR), master in the low byte: 0xFFFF = all masked
QOS_CALL std::uint16_t masks();

// Whether an interrupt on IRQ 7 or 15 is spurious: its in-service bit isn't
// set. Only reads; false for any other IRQ.
QOS_CALL bool is_spurious(std::uint8_t irq);

// What a spurious IRQ needs: no EOI of its own (nothing is in service), but
// for IRQ 15 the master's (it did take the cascade on IRQ 2); and it is
// counted
QOS_CALL void ignore_spurious(std::uint8_t irq);

// How many spurious interrupts arrived
QOS_CALL std::uint32_t spurious_count();

} // namespace qos::pic
