#pragma once

// The local APIC and the I/O APIC (QKernel, Src/cpp/kernel/interrupts/apic.cpp); the
// plan is Docs/APIC.md. init() finds both, maps their registers and reads
// what they are; enable() switches the local APIC on with its spurious and
// error vectors (milestone 3); self_test() takes one interrupt through it.
//
//   if (qos::apic::init() == qos::apic::Status::READY) {
//       qos::apic::print_status();	// "APIC 0xFEE00000 v0x14, I/O APIC ..."
//   }
//
// Found through CPUID (leaf 1 EDX bit 9), the MSR IA32_APIC_BASE (address,
// enabled, x2APIC mode) and the ACPI MADT (qos/kernel/acpi.h: I/O APICs,
// processors, overrides). Both register pages are mapped uncached in the
// kernel area (paging::LAPIC_PAGE, paging::IO_APIC_PAGE), so they are
// reachable in every address space. Only the xAPIC (memory-mapped) mode is
// used; only the first I/O APIC.

#include "qos/qos.h"
#include "qos/kernel/acpi.h"

#include <cstdint>

namespace qos::apic {

// Local APIC registers (offsets in its page; 32-bit accesses only)
constexpr std::uint32_t LAPIC_ID = 0x20;		// bits 24-31
constexpr std::uint32_t LAPIC_VERSION = 0x30;		// version bits 0-7, last LVT entry bits 16-23
constexpr std::uint32_t LAPIC_TPR = 0x80;		// task priority
constexpr std::uint32_t LAPIC_EOI = 0xB0;
constexpr std::uint32_t LAPIC_SVR = 0xF0;		// spurious vector, bit 8 = enabled
constexpr std::uint32_t LAPIC_ESR = 0x280;		// error status
constexpr std::uint32_t LAPIC_ICR_LOW = 0x300;		// interrupt command
constexpr std::uint32_t LAPIC_ICR_HIGH = 0x310;
constexpr std::uint32_t LAPIC_LVT_TIMER = 0x320;
constexpr std::uint32_t LAPIC_LVT_LINT0 = 0x350;
constexpr std::uint32_t LAPIC_LVT_LINT1 = 0x360;
constexpr std::uint32_t LAPIC_LVT_ERROR = 0x370;
constexpr std::uint32_t LAPIC_TIMER_INITIAL = 0x380;
constexpr std::uint32_t LAPIC_TIMER_CURRENT = 0x390;
constexpr std::uint32_t LAPIC_TIMER_DIVIDE = 0x3E0;

// I/O APIC: write the register's index to IOREGSEL, then use IOWIN
constexpr std::uint32_t IOREGSEL = 0x00;
constexpr std::uint32_t IOWIN = 0x10;
constexpr std::uint32_t IO_APIC_ID = 0x00;		// bits 24-27
constexpr std::uint32_t IO_APIC_VERSION = 0x01;		// version bits 0-7, last input bits 16-23
constexpr std::uint32_t IO_APIC_REDIRECTION = 0x10;	// input n: 0x10 + 2n (low), 0x11 + 2n (high)

// Vectors of the local APIC's own interrupts (Docs/APIC.md); the handlers
// are in irq.cpp
constexpr std::uint8_t TIMER_VECTOR = 0x30;
constexpr std::uint8_t ERROR_VECTOR = 0x31;
constexpr std::uint8_t SELF_TEST_VECTOR = 0x32;
constexpr std::uint8_t WAKE_VECTOR = 0x33;		// wakes a processor from hlt: an AP that has work, the BSP when an AP is free (qos::cpu)
constexpr std::uint8_t CALL_VECTOR = 0x34;		// runs cpu::run_on_all's function on the core it reaches
constexpr std::uint8_t END_VECTOR = 0x35;		// ends the ring 3 code it interrupts if its program is asked to end (usermode::end_if_asked)
constexpr std::uint8_t ALARM_VECTOR = 0x36;		// the time a program asked to be interrupted at (qos::program_alarm)
constexpr std::uint8_t SPURIOUS_VECTOR = 0xFF;
constexpr std::uint8_t IO_APIC_FIRST_VECTOR = 0x40;	// GSI n on 0x40 + n (24 inputs: up to 0x57)

enum class Status : std::uint8_t {
	NOT_PROBED,	// init() hasn't run
	READY,		// both found and mapped
	NO_APIC,	// CPUID: no local APIC (or no MSRs)
	SWITCHED_OFF,	// IA32_APIC_BASE: the APIC is disabled
	X2APIC_MODE,	// the BIOS left it in x2APIC mode: not supported yet
	NO_MADT,	// no ACPI MADT (or a bad checksum)
	NO_IO_APIC,	// the MADT lists no I/O APIC
};

struct Info {
	Status status;
	bool bsp;			// we are the boot processor
	bool x2apic;			// CPUID: x2APIC possible
	bool tsc_deadline;		// CPUID: TSC-deadline timer mode
	std::uint32_t lapic_address;	// physical, from IA32_APIC_BASE
	std::uint8_t lapic_id;
	std::uint8_t lapic_version;
	std::uint8_t lvt_count;		// LVT entries
	std::uint32_t io_apic_address;	// physical, from the MADT
	std::uint8_t io_apic_id;
	std::uint8_t io_apic_version;
	std::uint32_t io_apic_inputs;	// GSIs gsi_base .. gsi_base + inputs - 1
	std::uint32_t gsi_base;
};

// Find both APICs and map their registers; READY or why not. Reads the
// MADT, so not while the scratch page is in use. Only once.
QOS_CALL Status init();

// What init() found
QOS_CALL const Info &info();

// The MADT as init() read it (empty before, or without one)
QOS_CALL const acpi::Madt &madt();

// Register access; reads give 0 and writes do nothing unless init()
// returned READY (the pages are only mapped then)
QOS_CALL std::uint32_t lapic_read(std::uint32_t reg);
QOS_CALL void lapic_write(std::uint32_t reg, std::uint32_t value);
QOS_CALL std::uint32_t io_apic_read(std::uint32_t index);
QOS_CALL void io_apic_write(std::uint32_t index, std::uint32_t value);

// Switch the local APIC on (SVR: enabled, SPURIOUS_VECTOR), let every
// priority through (TPR 0), send its errors to ERROR_VECTOR and mask LINT0
// (the 8259's ExtINT: hardware interrupts come through the I/O APIC). Interrupts
// stay off (IF); nothing else is unmasked. False unless init() was READY.
QOS_CALL bool enable();

// Measure the LAPIC timer against the PIT (10 ms) and start it periodic at
// hz on TIMER_VECTOR; false without an enabled LAPIC or if the PIT didn't
// count down. Interrupts must be enabled (sti) for the ticks to arrive.
QOS_CALL bool start_timer(std::uint32_t hz);

// Timer ticks since start_timer
QOS_CALL std::uint32_t ticks();

// The LAPIC timer's counts (after its divider) per tick, as measured
QOS_CALL std::uint32_t timer_count_per_tick();

// Rest this processor about microseconds (at least 1 timer count): its own
// LAPIC timer, one-shot on WAKE_VECTOR, then hlt with interrupts on; any
// other interrupt wakes it sooner. For an AP waiting in a call (whose timer
// is otherwise unused); on the processor with the periodic tick (the BSP),
// or before start_timer, only a pause. Interrupts are as before afterwards.
QOS_CALL void nap(std::uint32_t microseconds);

// An interrupt on vector here, on an AP, after about microseconds: the same
// timer as nap's, so the last one asked for counts
QOS_CALL void interrupt_after(std::uint8_t vector, std::uint32_t microseconds);

// Route ISA IRQ irq through the I/O APIC to this processor, unmasked: on
// vector IO_APIC_FIRST_VECTOR + its GSI (the MADT's overrides decide the
// GSI, polarity and trigger; without one, GSI = irq, edge, active high).
// The vector, or 0 if the GSI isn't on the (first) I/O APIC or init()
// wasn't READY. The handler must call eoi().
QOS_CALL std::uint8_t route_isa_irq(std::uint8_t irq);

// End of interrupt: every APIC interrupt but the spurious one needs it
QOS_CALL void eoi();

// Send this processor an interrupt on vector (ICR, shorthand "self")
QOS_CALL void send_self_interrupt(std::uint8_t vector);

// Starting another processor (Docs/SMP.md): INIT puts the processor with
// this APIC ID into its wait-for-STARTUP state; STARTUP starts it in real
// mode at vector * 0x1000. Both wait until the local APIC has sent them.
QOS_CALL void send_init(std::uint8_t apic_id);
QOS_CALL void send_startup(std::uint8_t apic_id, std::uint8_t vector);

// An interrupt on vector for the processor with this APIC ID (an IPI);
// waits until the local APIC has sent it
QOS_CALL void send_ipi(std::uint8_t apic_id, std::uint8_t vector);

// The error status (ESR) since the last call: 0 = no error
QOS_CALL std::uint32_t take_error_status();

// Send a self-interrupt on SELF_TEST_VECTOR, let it in (sti, briefly) and
// wait until it has been handled; whether it came
QOS_CALL bool self_test();

// What irq_handler (irq.cpp) calls for the local APIC's vectors
QOS_CALL void handle_spurious();	// counted; no EOI (nothing is in service)
QOS_CALL void handle_error();		// ESR read and kept, counted, EOI
QOS_CALL void handle_self_test();	// counted, EOI
QOS_CALL void handle_timer();		// a tick counted, the tick functions run (qos/kernel/tick_functions.h), EOI

QOS_CALL std::uint32_t spurious_count();
QOS_CALL std::uint32_t error_count();
QOS_CALL std::uint32_t last_error_status();	// the ESR at the last error

// One boot line: what was found, or why there is no APIC
QOS_CALL void print_status();

} // namespace qos::apic
