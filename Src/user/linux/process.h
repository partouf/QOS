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

// clock_getres: every clock counts nanoseconds (QOS's from the TSC); into
// may be nullptr (only whether the clock exists)
std::int32_t clock_resolution(std::uint32_t clock, Time32 *into);
std::int32_t clock_resolution(std::uint32_t clock, Time64 *into);	// clock_getres_time64

// getgroups: the further groups of this program's user; size 0: only how many
std::int32_t groups(std::int32_t size, std::uint32_t *into);

// capget: no capabilities (a QOS program has none of Linux's), for the
// version header names (its 32-bit words: 3 for version 1, 6 for 2 and 3)
std::int32_t capabilities(const std::uint32_t *header, std::uint32_t *data);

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
// Linux's struct tms, in ticks of 1/100 s: the program's time as usage()
// gives it, all of it its own. The result: a clock's ticks
struct Times {
	std::intptr_t user, system, children_user, children_system;
};
std::intptr_t times(Times *into);

// rt_sigaction. No signal comes from outside on QOS: a handler is called
// only for one the program sends itself (children::send_signal), and
// SIGCHLD's in rt_sigsuspend (children::wait_for_signal)
struct SignalAction {
	std::uintptr_t handler, flags, restorer;
	std::uint32_t mask[2];
};
std::int32_t signal_action(std::uint32_t signal, const SignalAction *action, SignalAction *before);

// sigaltstack, per thread (threads.h). In the 64-bit image a handler with
// SA_ONSTACK runs on it, as on Linux (Go's signal handlers insist), one
// without it on the program's stack below its red zone; in the 32-bit one
// every handler runs on the stack of the system call it is delivered in.
struct SignalStack {
	std::uintptr_t base;
	std::int32_t flags;
	std::uintptr_t size;
};
std::int32_t alternate_stack(const SignalStack *now, SignalStack *before);

bool is_ignored(std::uint32_t signal);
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

// sched_yield: the core to the next program on it, where it is shared
// (QOS's YIELD 0), else back at once; without the lock meanwhile
std::int32_t give_way();

// Scheduling, as QOS has it: every thread runs as SCHED_OTHER (0) with
// priority 0, which may be set again; another policy (real time: FIFO, RR,
// DEADLINE) EPERM, as for a program without the right. id: 0 the caller,
// the program's number, or one of its threads' ids; ESRCH for another.
std::int32_t scheduling_policy(std::int32_t id);	// sched_getscheduler
std::int32_t scheduling_priority(std::int32_t id, std::int32_t *priority);	// sched_getparam: struct sched_param
// sched_setscheduler (policy), sched_setparam (policy -1: the one it has)
std::int32_t set_scheduling(std::int32_t id, std::int32_t policy, const std::int32_t *priority);
std::int32_t priority_limit(std::int32_t policy, bool is_most);	// sched_get_priority_max, _min

// sched_getaffinity: one processor (a program runs on one core), the
// first; its mask a word long
std::int32_t affinity(std::uintptr_t size, void *mask);

// getcpu: that processor, 0, in node 0
std::int32_t processor(std::uint32_t *cpu, std::uint32_t *node);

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
