#pragma once

// Starting the other processors (QKernel, Src/cpp/kernel/smp.cpp; the plan
// is Docs/SMP.md). Milestone 1: every enabled processor the MADT lists
// besides the boot processor (BSP) is woken (INIT, STARTUP, STARTUP), runs
// the trampoline Src/Root/ap_start.asm into protected mode and paging on a
// stack of its own, reaches ap_main in C++, reports itself and halts.

#include "qos/qos.h"

#include <cstdint>

namespace qos::smp {

constexpr std::uint32_t MAX_CPUS = 8;	// as acpi::MAX_PROCESSORS

// Wake the APs one after another; needs the local APIC enabled (apic::enable)
// and interrupts on (the waits are timed with the PIT, polled). Prints one
// line for an AP that didn't arrive, with how far it got.
QOS_CALL void start_application_processors();

// Processors the MADT lists as enabled (at most MAX_CPUS), and how many of
// them run: the BSP and every AP that reached ap_main
QOS_CALL std::uint32_t processor_count();
QOS_CALL std::uint32_t started_count();

// "CPUs: 0x04 of 0x04 started"
QOS_CALL void print_status();

} // namespace qos::smp
