#pragma once

// 64-bit division for QKernel, which has no libgcc (__udivdi3): a 64-bit
// value divided by a 32-bit one with two 32-bit DIVs.

#include <cstdint>

namespace qos::divide {

// value / divisor (divisor not 0); remainder gets value % divisor
inline std::uint64_t u64_by_u32(const std::uint64_t value, const std::uint32_t divisor, std::uint32_t &remainder)
{
	const auto high = static_cast<std::uint32_t>(value >> 32);
	const auto quotient_high = high / divisor;
	std::uint32_t quotient_low;
	// (high % divisor):low / divisor fits 32 bits, since high % divisor < divisor
	asm("div %4" : "=a"(quotient_low), "=d"(remainder)
		: "a"(static_cast<std::uint32_t>(value)), "d"(high % divisor), "rm"(divisor));
	return (std::uint64_t{quotient_high} << 32) | quotient_low;
}

inline std::uint64_t u64_by_u32(const std::uint64_t value, const std::uint32_t divisor)
{
	std::uint32_t remainder;
	return u64_by_u32(value, divisor, remainder);
}

} // namespace qos::divide
