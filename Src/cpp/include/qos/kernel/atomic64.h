#pragma once

// 64-bit values that another processor may read or write at any time
// (QKernel, Src/cpp/kernel/processors/atomic64.cpp), with cmpxchg8b. Not std::atomic or
// __atomic_load_n: for an i686 the compiler makes those with fild and fistp,
// and the x87's registers are the running program's (qos/kernel/fpu.h).
// In 64-bit code (the 64-bit image) one ordinary load or store does it.

#include "qos/qos.h"

#include <cstdint>

namespace qos::atomic64 {

QOS_CALL std::uint64_t load(const std::uint64_t &value);
QOS_CALL void store(std::uint64_t &value, std::uint64_t wanted);

} // namespace qos::atomic64
