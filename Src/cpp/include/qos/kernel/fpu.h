#pragma once

// The floating point registers of programs: the x87's and, if the processor
// has it, SSE's (QKernel, Src/cpp/kernel/processors/fpu.cpp). QKernel and the modules
// use neither (the build checks both), so system calls, module calls
// and interrupts leave them alone: only qos::tasks, switching between tasks
// on a shared core, saves and restores them, and usermode::run starts each
// program and thread with clean ones.
//
// With FXSR (every processor with SSE, and the Pentium II) all of it at once
// with fxsave and fxrstor; without, only the x87 with fnsave and frstor.
// AVX stays off (CR4.OSXSAVE): programs see that in CPUID.

#include "qos/qos.h"

#include <cstdint>

namespace qos::fpu {

// What is kept of a task (fxsave's 512 bytes, or fnsave's 108 in them)
struct alignas(16) State {
	std::uint8_t bytes[512];
};

// On each processor, before a program runs there: SSE on, errors in either
// as exceptions (#MF, #XM)
QOS_CALL void init();

QOS_CALL void save(State &state);

// Of the registers before, not even a pending x87 error is left (it would
// be raised here, in QKernel)
QOS_CALL void restore(const State &state);

// As after a reset: the x87 empty, SSE's registers 0, all errors masked
QOS_CALL void clean();

} // namespace qos::fpu
