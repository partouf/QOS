#pragma once
// The time for user programs, on QKernel's clocks (the system call CLOCK,
// qos/abi/syscall.h): both count nanoseconds (with the TSC; without one
// they step by the timer's 10 ms). libposix's clock_gettime,
// gettimeofday, nanosleep and times read them through here.
//
//   const auto now = qos::runtime::clock::monotonic();	// nullopt if the kernel refuses

#include <chrono>
#include <optional>

namespace qos::runtime::clock {

// Since QKernel started; never goes back
[[nodiscard]] std::optional<std::chrono::nanoseconds> monotonic();

// Since 1970-01-01 00:00 UTC (the RTC's at boot, or the last SET_CLOCK)
[[nodiscard]] std::optional<std::chrono::nanoseconds> utc();

} // namespace qos::runtime::clock
