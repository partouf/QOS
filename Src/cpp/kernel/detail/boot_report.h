// QKernel's boot lines on the screen and COM1 (boot_report.cpp; what they
// look like: Docs/Running.md)
#pragma once

#include "qos/abi/boot_info.h"
#include "qos/kernel/randomness.h"

namespace qos::kernel::detail {

// "CPU: PAE yes, NX yes; paging ..."
void print_cpu();

// "Memory: 0x.... MB usable in .. ranges, 0x........ frames free"
void print_memory(const qos::BootInfo &boot_info);

// "randomness: seeded from HPET jitter and RDSEED/RDRAND", or why not
void print_randomness(qos::randomness::Seeded seeded);

// The ATA disks the module ata found, by calling its exports directly
// (ring 0 to ring 0: the registered function itself)
void print_disks();

// The timer's ticks and the clocks, once the boot sequence is started
void print_clock();

} // namespace qos::kernel::detail
