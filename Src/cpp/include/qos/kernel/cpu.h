#pragma once

// Which processor (core) runs this code: a table of the cores QKernel
// started (QKernel, Src/cpp/kernel/cpu.cpp; Docs/SMP.md, milestone 2).
// Entry 0 is the boot processor (BSP); qos::smp adds one entry per
// application processor (AP) before waking it, and the AP marks itself
// running once it has found its own entry through current().
//
//   const auto *self = qos::cpu::current();	// nullptr before qos::smp ran
//   if (self != nullptr) {
//       ... self->number ...
//   }
//
// current() reads the core's own local APIC ID (every core sees its own
// local APIC at the same address) and looks it up in the table.

#include "qos/qos.h"

#include <cstdint>

namespace qos::cpu {

constexpr std::uint32_t MAX_CPUS = 8;	// as acpi::MAX_PROCESSORS

enum class State : std::uint8_t {
	STARTING,	// woken, hasn't arrived yet
	RUNNING,	// arrived and found itself through current() (the BSP: from the start)
	WRONG_ENTRY,	// arrived, but current() gave another entry: its APIC ID isn't the MADT's
	NOT_STARTED,	// didn't arrive in time
};

struct Cpu {
	std::uint32_t number;		// 0 = the BSP, then in starting order
	std::uint8_t apic_id;		// as the MADT lists it
	volatile State state;		// the core writes it itself, the BSP reads it
	std::uintptr_t stack_top;	// the stack it started on
};

// Add the next core, in state (the first one added is the BSP); nullptr if
// the table is full
QOS_CALL Cpu *add(std::uint8_t apic_id, std::uintptr_t stack_top, State state);

// The entry of the core that calls it; nullptr if its APIC ID isn't in the
// table (before qos::smp, or without a local APIC)
QOS_CALL Cpu *current();

// Entries in use, and one of them (number < count())
QOS_CALL std::uint32_t count();
QOS_CALL Cpu &get(std::uint32_t number);

// One line per core: "CPU 0x01: APIC 0x01, stack top 0xE0005000, running"
QOS_CALL void print_table();

// "  CPU 01" for the core that calls it, or nothing if it isn't known; the
// exception line ends with it (idt::set_exception_hooks)
QOS_CALL void print_current();

} // namespace qos::cpu
