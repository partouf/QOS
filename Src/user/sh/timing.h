// Timing a pipeline ("time a | b")
#pragma once

#include <cstdint>

namespace sh::timing {

// From now until report()
void start();
bool is_timing();

// A program of the pipeline ended: its CPU time counts
void count(std::uint32_t program);

// On the standard error: how long it took ("real"), and the CPU time of the
// programs counted ("cpu"; not of programs they started), or without any,
// for a builtin, the shell's own. Ends the timing.
void report();

} // namespace sh::timing
