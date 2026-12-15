// The Linux system calls about the program and the machine: time, random
// bytes, limits
#pragma once

#include <cstdint>

namespace linux_layer::process {

struct Time32 {
	std::int32_t seconds, nanoseconds;
};
struct Time64 {
	std::int64_t seconds, nanoseconds;
};
std::int32_t clock_time(std::uint32_t clock, Time32 &into);	// clock_gettime
std::int32_t clock_time(std::uint32_t clock, Time64 &into);	// clock_gettime64

std::int32_t random(void *into, std::uint32_t length);	// getrandom

struct Limit {
	std::uint32_t current, maximum;
};
std::int32_t limit(std::uint32_t resource, Limit &into);	// ugetrlimit

} // namespace linux_layer::process
