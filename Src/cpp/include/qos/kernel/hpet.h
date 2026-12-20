#pragma once
// The HPET, the high precision event timer (QKernel only,
// Src/cpp/kernel/time/hpet.cpp): its own crystal (14.318 MHz on most PCs, 100 MHz
// in QEMU), found through the ACPI table HPET. For now only its main
// counter, as the second clock of the jitter harvest (Docs/Random.md);
// its timers' interrupts are unused.
#include "qos/qos.h"

#include <cstdint>

namespace qos::hpet {

// Find the HPET (ACPI table HPET), map its registers and start its main
// counter if it stands still (the E-350's BIOS leaves it stopped); false
// if there is none. Once, at boot.
QOS_CALL bool start();

// Whether start() found it and it counts
QOS_CALL bool is_running();

// The main counter's low 32 bits: it counts up at the HPET's rate and
// wraps (the counter is only 32 bits wide on some machines)
QOS_CALL std::uint32_t counter();

// One tick, in femtoseconds (69,841,278 at 14.318 MHz); 0 without an HPET
QOS_CALL std::uint32_t period_fs();

} // namespace qos::hpet
