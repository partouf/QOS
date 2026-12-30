// The Linux program's threads, on QOS's (libpthread, QKernel's module
// threads): clone with CLONE_THREAD starts one; and what belongs to each:
// its thread bases (memory.h), its Linux thread id, the word to clear at
// its end, the signals queued for it. With them the lock around the system
// calls, POSIX timers and rt_sigtimedwait, which glibc's timers with a
// thread (SIGEV_THREAD) wait in.
#pragma once

#include "process.h"
#include "system_calls.h"

#include "qos/abi/syscall.h"

#include <cstdint>

namespace linux_layer::threads {

// The others' ids: above every program number (a pid), one more for each
// thread started, never reused in the program
constexpr std::int32_t FIRST_THREAD_ID = 0x40000000;

#if defined(__x86_64__)
// This layer's stack for the program's system calls on one thread: GS's
// base points here (SET_THREAD_BASE's layer base), and the entry
// (system_calls.cpp) reads both words. A Linux program's stack may be too
// small for this layer's calls: Go's goroutines start with 2KB.
struct EntryStack {
	std::uintptr_t bottom;
	std::uintptr_t top;	// 0: none yet; lower while a handler runs, below what is in use
	std::uintptr_t end;	// of its memory
	std::uintptr_t rax;	// the interrupted program's, for a moment (linux_interrupted_entry)
	qos::syscall::Interrupted interrupted;	// QKernel's (INTERRUPT_AT)
	struct Thread *thread;	// whose it is
};
#endif

struct Thread {
#if defined(__x86_64__)
	EntryStack entry_stack;	// kept with the record when it is reused
#endif
	bool is_used;
	std::uint32_t kernel_id;	// ::threads::self() in it (threads::MAIN for the first)
	std::int32_t id;		// Linux's: the program's number for the first, FIRST_THREAD_ID and up for the others
	std::uintptr_t own_base;	// this layer's thread-local storage in it
	std::uintptr_t program_base;	// the program's (CLONE_SETTLS, arch_prctl, set_thread_area)
	std::uintptr_t base_now;	// the one set (SET_THREAD_BASE)
#if !defined(__x86_64__)
	std::uint32_t program_gs;	// GS as it last called
	std::uint32_t own_gs;
#endif
	std::int32_t *clear_at_end;	// CLONE_CHILD_CLEARTID, set_tid_address: 0 there and a futex wake
	std::uint32_t signal_count;	// one more for each signal queued for it (what rt_sigtimedwait waits on)
	std::uint64_t blocked = 0;	// its signal mask: bit signal - 1 (rt_sigprocmask, and a handler's while it runs)
	std::uint64_t looked_at = 0;	// the TSC when before_call last read the time
	std::int64_t turn_since = 0;	// since when it has had its core (nanoseconds, monotonic; 0: not yet)
	process::SignalStack alternate{0, 2, 0};	// sigaltstack's (SS_DISABLE: none)
	// its timers interrupt it while it computes (INTERRUPT_AT); both also
	// changed by the interrupt, in the middle of anything
	volatile bool is_in_call = false;	// this layer runs, and looks at the timers before it goes back
	volatile std::int64_t interrupted_at = 0;	// when QKernel will (nanoseconds, monotonic; 0: not)
	const system_calls::Registers *call = nullptr;	// the system call it is in (the innermost), for a handler's stack
};

// The calling thread's (the first while no other was started: then without
// asking the kernel)
Thread &current();

// The first thread's entry stack made and in use (before the program's
// first system call); false if there is no memory for it. Nothing in the
// 32-bit image (its calls run on the program's stack).
bool prepare_first();

// Signal masks, as Linux keeps them per thread: rt_sigprocmask (how:
// SIG_BLOCK, SIG_UNBLOCK, SIG_SETMASK; size 8; SIGKILL and SIGSTOP never
// blocked). A blocked signal stays queued until it isn't.
std::int32_t signal_mask(std::uint32_t how, const std::uint64_t *set, std::uint64_t *before, std::uintptr_t size);
constexpr std::uint64_t bit_of(const std::uint32_t signal) { return std::uint64_t{1} << (signal - 1); }
// For a signal to the whole program (SIGCHLD): the first thread that
// doesn't block it, the first thread if all do
Thread &receiver_of(std::uint32_t signal);
// Whether the calling thread has a queued signal that is not blocked and
// has a handler: a wait ends with EINTR for it
bool has_deliverable();
// Nanoseconds until the first armed timer expires; -1: none is
std::int64_t until_next_timer();
Thread *with_id(std::int32_t id);	// nullptr: no thread of the program has it

// A system call as a point to give a shared core away (Docs/Cooperative.md):
// a thread that has had its core for 10 ms since it last rested gives it
// away once (YIELD 0, back at once where the core isn't shared), so that the
// other programs on it get turns while a Linux program computes. Before the
// call, without the lock; the time is read only about once per million TSC
// cycles. The TSC now, for after_call.
std::uint64_t before_call();
// After it: a call that took that long waited, so its turn starts again
void after_call(std::uint64_t started);

// In a copy of the program (fork), first thing: caller, the record of the
// thread that made the copy (taken before), is the only thread's from now
// on, as the first; the others' records are free again (only the calling
// thread goes on in a copy)
void become_only(const Thread &caller);

// The lock every system call runs under (this layer's tables aren't for
// more threads at once). A call that waits lets it go meanwhile (Unlocked).
void lock();
void unlock();
// The call the lock's holder carries out (for the trace)
void note_call(std::uintptr_t number);

class Unlocked {
public:
	Unlocked() { unlock(); }
	~Unlocked() { lock(); }
	Unlocked(const Unlocked &) = delete;
	Unlocked &operator=(const Unlocked &) = delete;
};

// clone (and clone3) with CLONE_THREAD: a thread that goes on from the
// system call as the caller would, with 0, on the stack that ends at stack,
// with tls as its thread base (CLONE_SETTLS); its id, or an error
std::int32_t start(const system_calls::Registers &registers, std::uint64_t flags, std::uintptr_t stack,
	std::int32_t *parent_id, std::int32_t *child_id, std::uintptr_t tls);

// exit in a thread that isn't the first: it ends, after clearing and waking
// its clear_at_end; the program goes on. In the first: false (the program ends).
bool end_current();

// A signal for thread (tgkill and the timers): queued, and the thread woken
// if it waits for one
void queue(Thread &thread, std::uint32_t signal, std::int32_t code, std::int32_t timer, std::uintptr_t value);

// Linux's siginfo_t: what is in it here
struct SignalInformation {
	std::int32_t signal, error, code;
#if defined(__x86_64__)
	std::int32_t padding;
#endif
	std::int32_t timer;	// si_tid (SI_TIMER) / si_pid
	std::int32_t overrun;	// si_overrun / si_uid
	std::uintptr_t value;	// si_value
	char rest[128 - 3 * sizeof(std::int32_t) - (sizeof(std::uintptr_t) == 8 ? 4 : 0) - 2 * sizeof(std::int32_t)
		- sizeof(std::uintptr_t)];
};
static_assert(sizeof(SignalInformation) == 128);

// rt_sigtimedwait: a signal of set queued for the calling thread, waited
// for (timeout nullptr: for good); its number, or EAGAIN when the time is up
template <typename Time>
std::int32_t wait_for_signal(const std::uint64_t *set, SignalInformation *into, const Time *timeout);

// At the end of a system call: the timers that have expired fire, and a
// signal queued for the calling thread that has a handler goes to it
void deliver_pending();

// Back to the program (from a system call, to a signal handler, from an
// interrupt): the lock let go, the program's thread base set, and the
// thread's next timer armed, which interrupts it if it makes no system call
// before then
void go_on_in_program();
// When the first timer expires whose signal the calling thread would get now
// and do something with (nanoseconds, monotonic; 0: none)
std::int64_t next_interruption();

// POSIX timers (timer_create, timer_settime, timer_gettime,
// timer_getoverrun, timer_delete): on the clock asked for; expiring, they
// queue their signal for the thread asked for (SIGEV_THREAD_ID) or the
// first. SIGEV_NONE: none.
struct SignalEvent {
	std::uintptr_t value;
	std::int32_t signal, notify;
	std::int32_t thread;	// SIGEV_THREAD_ID's
};
struct TimerSetting {
	process::Time interval, value;
};
std::int32_t create_timer(std::uint32_t clock, const SignalEvent *event, std::int32_t *id);
std::int32_t set_timer(std::int32_t id, std::uint32_t flags, const TimerSetting &setting, TimerSetting *before);
std::int32_t get_timer(std::int32_t id, TimerSetting &into);
std::int32_t delete_timer(std::int32_t id);

// setitimer, getitimer, alarm: ITIMER_REAL is a POSIX timer of its own
// (made at its first use) on CLOCK_MONOTONIC that raises SIGALRM, as Linux's.
// ITIMER_VIRTUAL and ITIMER_PROF count the program's processor time, which
// QOS doesn't measure: refused (EINVAL), as an unknown timer is.
struct IntervalTimer {	// Linux's struct itimerval: two struct timeval
	long interval_seconds, interval_microseconds;
	long value_seconds, value_microseconds;
};
std::int32_t set_interval_timer(std::uint32_t which, const IntervalTimer *value, IntervalTimer *before);
std::int32_t get_interval_timer(std::uint32_t which, IntervalTimer &into);
// alarm(seconds): ITIMER_REAL once, after seconds (0: none); the seconds
// the one before had left
std::int32_t alarm_after(std::uint32_t seconds);

} // namespace linux_layer::threads
