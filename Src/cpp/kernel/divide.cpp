// 64-bit division (see qos/kernel/divide.h)
#include "qos/kernel/divide.h"

#include <cstdint>

namespace qos::divide {

QOS_CALL std::uint64_t u64_by_u32(const std::uint64_t value, const std::uint32_t divisor, std::uint32_t &remainder)
{
	const auto high = static_cast<std::uint32_t>(value >> 32);
	const auto quotient_high = high / divisor;
	std::uint32_t quotient_low;
	// (high % divisor):low / divisor fits 32 bits, since high % divisor < divisor
	asm("div %4" : "=a"(quotient_low), "=d"(remainder)
		: "a"(static_cast<std::uint32_t>(value)), "d"(high % divisor), "rm"(divisor));
	return (std::uint64_t{quotient_high} << 32) | quotient_low;
}

QOS_CALL std::uint64_t u64_by_u32(const std::uint64_t value, const std::uint32_t divisor)
{
	std::uint32_t remainder;
	return u64_by_u32(value, divisor, remainder);
}

} // namespace qos::divide
