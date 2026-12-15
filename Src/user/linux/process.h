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

// clock_nanosleep (and nanosleep): for wanted, or with ABSOLUTE until then;
// always to the end, as no signal comes
std::int32_t sleep(std::uint32_t clock, std::uint32_t flags, const Time32 &wanted);
std::int32_t sleep(std::uint32_t clock, std::uint32_t flags, const Time64 &wanted);

std::int32_t time_of_day(Time32 *into);	// gettimeofday: microseconds in nanoseconds' place

// rt_sigaction: taken, but no signal comes from outside on QOS, so no
// handler is ever called; the one before is always the default
struct SignalAction {
	std::uint32_t handler, flags, restorer;
	std::uint32_t mask[2];
};
std::int32_t signal_action(SignalAction *before);

// Linux's struct new_utsname
struct SystemName {
	char system[65], node[65], release[65], version[65], machine[65], domain[65];
};
std::int32_t system_name(SystemName &into);	// uname

// prctl: only naming the thread (nobody sees the name), else EINVAL
std::int32_t control(std::uint32_t option);

std::int32_t random(void *into, std::uint32_t length);	// getrandom

struct Limit {
	std::uint32_t current, maximum;
};
std::int32_t limit(std::uint32_t resource, Limit &into);	// ugetrlimit

} // namespace linux_layer::process
