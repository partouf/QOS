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

} // namespace perf::counters
