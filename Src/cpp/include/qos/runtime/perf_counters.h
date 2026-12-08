#pragma once
// For user programs (Src/user/): the performance counters the module perf
// switched on at boot (Docs/Perf.md), read in the program itself with
// rdpmc, without entering the kernel. The counters count rings 0 and 3:
// what a system call or module call costs in the kernel is included.
//
//   const qos::runtime::PerfCounters counters;	// asks perf::info once
//   if (counters.available()) {
//       const auto before = counters.read();
//       ... the code to measure ...
//       const auto spent = counters.read() - before;	// spent.instructions, ...
//   }
//
// Intel: the fixed counters (instructions retired, core cycles, reference
// cycles); AMD: counters 0 and 1 (cycles not halted, instructions retired)
// and the TSC as the reference cycles (invariant on the E-350).
#include "qos/modules/perf.h"

#include <cstdint>
#include <string_view>

namespace qos::runtime {

struct PerfCounts {
	std::uint64_t instructions;
	std::uint64_t cycles;			// core cycles: they change with the clock speed
	std::uint64_t reference_cycles;		// at a fixed rate (the TSC's)
};

PerfCounts operator-(const PerfCounts &after, const PerfCounts &before);

class PerfCounters {
public:
	// Asks the module perf (looked up at run time) what it switched on
	PerfCounters();

	// Whether there are counters to read (the module perf found some)
	bool available() const;

	// "Intel", "AMD" or "none"
	std::string_view vendor() const;

	// The counters now (lfence before and after: earlier instructions are
	// done before, later ones haven't started); zeros without counters
	PerfCounts read() const;

private:
	perf::Vendor vendor_;
};

} // namespace qos::runtime
