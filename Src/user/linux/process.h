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
// The program's own struct timespec (and timeval): its width's
#if defined(__x86_64__)
using Time = Time64;
#else
using Time = Time32;
#endif
std::int32_t clock_time(std::uint32_t clock, Time32 &into);	// clock_gettime
std::int32_t clock_time(std::uint32_t clock, Time64 &into);	// clock_gettime64

// clock_nanosleep (and nanosleep): for wanted, or with ABSOLUTE until then;
// always to the end, as no signal comes
std::int32_t sleep(std::uint32_t clock, std::uint32_t flags, const Time32 &wanted);
std::int32_t sleep(std::uint32_t clock, std::uint32_t flags, const Time64 &wanted);

std::int32_t time_of_day(Time *into);	// gettimeofday: microseconds in nanoseconds' place
std::intptr_t seconds(std::intptr_t *into);	// time: since 1970, also into if it isn't nullptr

// getrusage: the time the program ran; the rest isn't counted
struct Usage {
	std::intptr_t seconds, microseconds;	// its own time
	std::intptr_t others[16];		// the system's, and what else Linux counts
};
std::int32_t usage(std::int32_t whose, Usage *into);

// rt_sigaction. No signal comes from outside on QOS: a handler is called
// only for one the program sends itself (children::send_signal), and
// SIGCHLD's in rt_sigsuspend (children::wait_for_signal)
struct SignalAction {
	std::uintptr_t handler, flags, restorer;
	std::uint32_t mask[2];
};
std::int32_t signal_action(std::uint32_t signal, const SignalAction *action, SignalAction *before);

// sigaltstack: accepted, but a handler always runs on the program's stack
// (it is called from a system call, children.h): the one before is none
struct SignalStack {
	std::uintptr_t base;
	std::int32_t flags;
	std::uintptr_t size;
};
std::int32_t alternate_stack(SignalStack *before);

bool has_handler(std::uint32_t signal);	// one of the program's, not SIG_DFL or SIG_IGN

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

// Linux's struct sysinfo: the time since QOS started, its memory (the
// module memory's frames), one process; no load or swap
struct SystemInfo {
	std::intptr_t uptime;
	std::uintptr_t loads[3];
	std::uintptr_t total_memory, free_memory, shared_memory, buffer_memory, total_swap, free_swap;
	std::uint16_t processes, reserved;
	std::uintptr_t total_high, free_high;
	std::uint32_t memory_unit;
	char rest[20 - 2 * sizeof(std::uintptr_t) - sizeof(std::uint32_t)];
};
std::int32_t system_info(SystemInfo &into);	// sysinfo

// sched_getaffinity: one processor (a program runs on one core), the
// first; its mask a word long
std::int32_t affinity(std::uintptr_t size, void *mask);

struct Limit {
	std::uintptr_t current, maximum;
};
std::int32_t limit(std::uint32_t resource, Limit &into);	// ugetrlimit, getrlimit

// prlimit64: the program's own (0 or its number); a new limit is refused
struct Limit64 {
	std::uint64_t current, maximum;
};
std::int32_t limit(std::int32_t program, std::uint32_t resource, const Limit64 *wanted, Limit64 *into);

} // namespace linux_layer::process
