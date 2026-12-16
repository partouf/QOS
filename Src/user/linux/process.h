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

// getrusage: the time the program ran; the rest isn't counted
struct Usage {
	std::int32_t seconds, microseconds;	// its own time
	std::int32_t others[16];		// the system's, and what else Linux counts
};
std::int32_t usage(std::int32_t whose, Usage *into);

// rt_sigaction. No signal comes from outside on QOS: a handler is called
// only for one the program sends itself (children::send_signal), and
// SIGCHLD's in rt_sigsuspend (children::wait_for_signal)
struct SignalAction {
	std::uint32_t handler, flags, restorer;
	std::uint32_t mask[2];
};
std::int32_t signal_action(std::uint32_t signal, const SignalAction *action, SignalAction *before);

// What the program does with signal: its handler called (IS_HANDLED),
// nothing, or still to be done: what the signal does by itself
enum class Delivered : std::uint8_t { IS_HANDLED, IS_IGNORED, BY_DEFAULT };
Delivered deliver(std::uint32_t signal);

// At exec: no handlers any more, what was ignored stays so
void forget_handlers();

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
