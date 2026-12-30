#pragma once

// The running thread's x87, SSE and AVX registers, all that QKernel has
// switched on (Docs/Avx.md), kept and put back around code that may change
// them: a copy of the program, a Linux program's signal handler.
//
//   auto *const kept = alloca(floating_point::room());
//   floating_point::save(kept);
//   ...
//   floating_point::restore(kept);

#include <cstddef>

namespace qos::runtime::floating_point {

// The bytes save() needs, wherever they lie
std::size_t room();

void save(void *into);
void restore(const void *from);

} // namespace qos::runtime::floating_point
