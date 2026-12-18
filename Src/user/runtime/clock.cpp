// The time for user programs (qos/runtime/clock.h)
#include "qos/runtime/clock.h"

#include "qos/abi/syscall.h"
#include "qos/runtime/system_call.h"

#include <cstdint>

namespace qos::runtime::clock::detail {

std::optional<std::chrono::nanoseconds> read(const std::uint32_t clock)
{
	std::int64_t nanoseconds = 0;
	if (system_call(syscall::CLOCK, clock, reinterpret_cast<std::uintptr_t>(&nanoseconds)) != 0) {
		return std::nullopt;
	}
	return std::chrono::nanoseconds{nanoseconds};
}

} // namespace qos::runtime::clock::detail

namespace qos::runtime::clock {

std::optional<std::chrono::nanoseconds> monotonic()
{
	return detail::read(syscall::MONOTONIC_CLOCK);
}

std::optional<std::chrono::nanoseconds> utc()
{
	return detail::read(syscall::UTC_CLOCK);
}

} // namespace qos::runtime::clock
