#pragma once
// The performance counters (counters.cpp): found with CPUID (Intel's
// architectural ones, version 2 and up; AMD's from family 10h) and
// switched on on every core by QKernel's module cpus: each core has its
// own counters and its own CR4 (rdpmc allowed in ring 3).
#include "qos/modules/perf.h"

namespace perf::counters {

// Finds the counters and switches them on; one line on the screen
void start();
const Info &found();	// vendor NONE: none

// Whether processor cpu's counters were set up (cpus::run_on_all may leave
// out a core that doesn't answer; it may still do it later): until then
// nothing of it may be claimed or read (rdpmc without CR4.PCE is a #GP)
bool is_set_up(std::uint32_t cpu);

// What start() set counting (selections as perf::claim takes them): AMD's
// general counters 0 and 1, Intel's fixed counters 0 to 2 (rdpmc's number
// INTEL_FIXED + n)
constexpr std::uint64_t BOTH_RINGS = COUNT_USER | COUNT_KERNEL;
constexpr std::uint64_t AMD_CYCLES = 0x76 | BOTH_RINGS;
constexpr std::uint64_t AMD_INSTRUCTIONS = 0xC0 | BOTH_RINGS;
constexpr std::uint64_t INTEL_INSTRUCTIONS = 0xC0 | BOTH_RINGS;
constexpr std::uint64_t INTEL_CYCLES = 0x3C | BOTH_RINGS;
constexpr std::uint64_t INTEL_REFERENCE = INTEL_REFERENCE_CYCLES | BOTH_RINGS;
constexpr std::uint32_t INTEL_FIXED = 0x40000000;

// The calling processor's general counter number counter counts selection
// from 0 on (switched on; Intel: in IA32_PERF_GLOBAL_CTRL too). Interrupts
// off.
void count_here(std::uint32_t counter, std::uint64_t selection);

} // namespace perf::counters
