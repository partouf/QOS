#pragma once

// The floating point registers of programs: the x87's and, if the processor
// has them, SSE's and AVX's (QKernel, Src/cpp/kernel/processors/fpu.cpp).
// QKernel and the modules use none (the build checks both), so system calls,
// module calls and interrupts leave them alone: only qos::tasks, switching
// between tasks on a shared core, saves and restores them, and usermode::run
// starts each program and thread with clean ones.
//
// With AVX (64-bit only) all of it with xsave and xrstor, of the parts XCR0
// has on; with FXSR (every processor with SSE, and the Pentium II) with
// fxsave and fxrstor; without, only the x87 with fnsave and frstor. A
// program sees in CPUID and XCR0 what is on. Docs/Avx.md.

#include "qos/qos.h"

namespace qos::fpu {

// What is kept of a task: its size depends on the processor
struct State;

// On each processor, before a program runs there: SSE and AVX on, errors in
// any as exceptions (#MF, #XM)
QOS_CALL void init();

// Room for one, to save into; nullptr if the heap is full. Never given back:
// a task's place is used again. After init().
QOS_CALL State *make_state();

QOS_CALL void save(State &state);

// Of the registers before, not even a pending x87 error is left (it would
// be raised here, in QKernel)
QOS_CALL void restore(const State &state);

// As after a reset: the x87 empty, the vector registers 0, all errors masked
QOS_CALL void clean();

} // namespace qos::fpu
