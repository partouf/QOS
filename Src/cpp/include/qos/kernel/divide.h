#pragma once

// 64-bit division for QKernel, which has no libgcc (__udivdi3): a 64-bit
// value divided by a 32-bit one with two 32-bit DIVs.

#include "qos/qos.h"

#include <cstdint>

namespace qos::divide {

// value / divisor (divisor not 0); remainder gets value % divisor
QOS_CALL std::uint64_t u64_by_u32(std::uint64_t value, std::uint32_t divisor, std::uint32_t &remainder);

QOS_CALL std::uint64_t u64_by_u32(std::uint64_t value, std::uint32_t divisor);

} // namespace qos::divide
