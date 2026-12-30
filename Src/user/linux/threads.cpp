// The Linux program's threads (threads.h)
#include "threads.h"
#include "children.h"
#include "memory.h"
#include "tracing.h"
#include "translation.h"

#include "../compat/posix/threads/waiting.h"
#include "qos/modules/threads.h"
#include "qos/runtime/clock.h"
#include "qos/runtime/programs.h"
#include "qos/runtime/system_call.h"
#include "qos/runtime/thread_storage.h"
#include "qos/abi/syscall.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <ctime>
#include <new>
#include <pthread.h>
#include <unistd.h>
#include <vector>

namespace linux_layer::threads::detail {

namespace waiting = qos::posix::waiting;

std::atomic<bool> has_others{false};	// a thread was ever started: current() asks the kernel from then on
pthread_mutex_t calls_lock = PTHREAD_MUTEX_INITIALIZER;
// who holds it, and in which call (the trace names them when a thread waits long)
std::int32_t lock_holder = 0;
std::uintptr_t holder_call = 0;

// A signal queued for a thread
struct Pending {
	std::uint32_t signal;
	std::int32_t code;
	std::int32_t timer;
	std::uintptr_t value;
};

// A thread's record and the signals queued for it. The first thread's node
// heads a list that only grows (a node is reused once its thread ended),
// so a record never moves: current() walks the list without the lock,
// start() adds to it under the lock (the new node published last).
struct Node {
	Thread thread;	// first: a Thread is its Node
	std::vector<Pending> pending;
	Node *next;
};
Node first_node;
std::int32_t last_id = FIRST_THREAD_ID;	// the last thread's id

Node *next_of(const Node &node)
{
	return __atomic_load_n(&node.next, __ATOMIC_ACQUIRE);
}

Node &node_of(Thread &thread)
{
	return *reinterpret_cast<Node *>(&thread);
}

std::vector<Pending> &pending_of(Thread &thread)
{
	return node_of(thread).pending;
}

// A node whose thread ended, else a new one at the end of the list;
// nullptr if there is no memory (under the lock)
Node *free_node()
{
	auto *node = &first_node;
	for (;;) {
		auto *next = next_of(*node);
		if (node != &first_node && !node->thread.is_used) {
			return node;
		}
		if (next == nullptr) {
			break;
		}
		node = next;
	}
	auto *made = new (std::nothrow) Node{};
	if (made != nullptr) {
		__atomic_store_n(&node->next, made, __ATOMIC_RELEASE);
	}
	return made;
}

constexpr std::int32_t BY_TIMER = -2;	// si_code SI_TIMER
// sigev_notify: SIGEV_SIGNAL, SIGEV_NONE, SIGEV_THREAD_ID
constexpr std::int32_t NOTIFY_SIGNAL = 0, NOTIFY_NONE = 1, NOTIFY_THREAD = 4;
constexpr std::uint32_t ALARM = 14;	// SIGALRM: a timer's without a sigevent
constexpr std::uint32_t ABSOLUTE = 1;	// TIMER_ABSTIME
constexpr std::int64_t SECOND = 1000000000;

struct Timer {
	bool is_used;
	clockid_t clock;
	SignalEvent event;
	std::int64_t expiry;	// on its clock, nanoseconds; 0: not armed
	std::int64_t interval;
	std::int32_t overrun;
};
constexpr std::uint32_t MOST_TIMERS = 32;
Timer timers[MOST_TIMERS];
constexpr std::int32_t NO_TIMER = -1;
std::int32_t real_timer = NO_TIMER;	// ITIMER_REAL's, once made

#if defined(__x86_64__)
constexpr std::size_t ENTRY_STACK_SIZE = 256 * 1024;
constexpr std::uintptr_t LAYER_BASE = 1;	// SET_THREAD_BASE's which: GS's base

// thread's entry stack, made once for its record; false if there is no memory
bool has_entry_stack(Thread &thread)
{
	if (thread.entry_stack.top != 0) {
		return true;
	}
	auto *const memory = new (std::nothrow) std::byte[ENTRY_STACK_SIZE];
	if (memory == nullptr) {
		return false;
	}
	const auto bottom = reinterpret_cast<std::uintptr_t>(memory);
	const auto end = (bottom + ENTRY_STACK_SIZE) & ~std::uintptr_t{15};
	thread.entry_stack = {.bottom = bottom, .top = end, .end = end, .rax = 0, .interrupted = {}, .thread = nullptr};
	return true;
}

// The calling thread's system calls on thread's entry stack from now on
void use_entry_stack(Thread &thread)
{
	thread.entry_stack.thread = &thread;
	qos::runtime::system_call(qos::syscall::SET_THREAD_BASE, reinterpret_cast<std::uintptr_t>(&thread.entry_stack), LAYER_BASE);
}
#endif

Thread &first()
{
	auto &thread = first_node.thread;
	if (!thread.is_used) {
		thread.is_used = true;
		thread.kernel_id = ::threads::MAIN;
		thread.id = getpid();
	}
	return thread;
}

std::int64_t now(const clockid_t clock)
{
	timespec time;
	clock_gettime(clock, &time);
	return std::int64_t{time.tv_sec} * SECOND + time.tv_nsec;
}

std::int64_t nanoseconds_of(const process::Time &time)
{
	return std::int64_t{time.seconds} * SECOND + time.nanoseconds;
}

process::Time time_of(const std::int64_t nanoseconds)
{
	return {static_cast<decltype(process::Time::seconds)>(nanoseconds / SECOND),
		static_cast<decltype(process::Time::nanoseconds)>(nanoseconds % SECOND)};
}

Timer *timer_of(const std::int32_t id)
{
	return id >= 0 && static_cast<std::uint32_t>(id) < MOST_TIMERS && timers[id].is_used ? &timers[id] : nullptr;
}

// The thread that gets a timer's signal: the one it names; else the first if
// it is in a system call or the one that looks, else the one that looks (a
// signal is for any thread that doesn't block it). nullptr: that thread ended
Thread *receiver_of(const Timer &timer)
{
	if (timer.event.notify == NOTIFY_THREAD) {
		return with_id(timer.event.thread);
	}
	const auto signal = bit_of(static_cast<std::uint32_t>(timer.event.signal));
	auto &looking = current();
	auto &main = first();
	if ((main.blocked & signal) == 0 && (main.is_in_call || &main == &looking)) {
		return &main;
	}
	return (looking.blocked & signal) == 0 ? &looking : &threads::receiver_of(static_cast<std::uint32_t>(timer.event.signal));
}

// The timers whose time has come queue their signal (the lock held)
void fire_expired()
{
	for (std::uint32_t id = 0; id < MOST_TIMERS; ++id) {
		auto &timer = timers[id];
		if (!timer.is_used || timer.expiry == 0) {
			continue;
		}
		const auto at = now(timer.clock);
		if (timer.expiry > at) {
			continue;
		}
		if (timer.interval != 0) {
			const auto missed = (at - timer.expiry) / timer.interval;
			timer.overrun = static_cast<std::int32_t>(std::min<std::int64_t>(missed, 0x7FFFFFFF));
			timer.expiry += (missed + 1) * timer.interval;
		} else {
			timer.expiry = 0;
		}
		if (timer.event.notify == NOTIFY_NONE) {
			continue;
		}
		auto *target = receiver_of(timer);
		if (target != nullptr) {
			queue(*target, static_cast<std::uint32_t>(timer.event.signal), BY_TIMER, static_cast<std::int32_t>(id),
				timer.event.value);
		}
	}
}

bool is_in(const std::uint64_t *set, const std::uint32_t signal)
{
	return signal >= 1 && signal <= 64 && (*set >> (signal - 1) & 1) != 0;
}

// Where a started thread begins (libpthread's thread, this layer's
// thread-local storage in use): it is the program's from here on
struct Start {
	Thread *thread;
	children::Frame frame;
	std::uintptr_t stack;
	std::int32_t *child_id;
};

void *begin(void *argument)
{
	const auto start = *static_cast<Start *>(argument);
	delete static_cast<Start *>(argument);
	auto &thread = *start.thread;
#if defined(__x86_64__)
	use_entry_stack(thread);
#endif
	thread.kernel_id = ::threads::self();
	thread.own_base = qos::runtime::thread_storage::current();
	thread.base_now = thread.own_base;
#if !defined(__x86_64__)
	thread.own_gs = thread.program_gs = first().program_gs;	// the same selector: each thread's own base
#endif
	if (start.child_id != nullptr) {
		*start.child_id = thread.id;	// CLONE_CHILD_SETTID
	}
	memory::leave_to_program();
	children::go_on(start.frame, start.stack);
}

} // namespace linux_layer::threads::detail

namespace linux_layer::threads::detail {

constexpr std::uint64_t LOOK_CYCLES = 1000000;	// TSC cycles between two reads of the time
constexpr std::int64_t TURN_NANOSECONDS = 10000000;	// 10 ms

std::int64_t now()
{
	const auto time = qos::runtime::clock::monotonic();
	return time.has_value() ? time->count() : 0;
}

} // namespace linux_layer::threads::detail

namespace linux_layer::threads {

void become_only(const Thread &caller)
{
	const Thread kept = caller;	// (caller may be the first's record)
	for (auto *node = &detail::first_node; node != nullptr; node = detail::next_of(*node)) {
		node->thread.is_used = false;
		node->pending.clear();
	}
	auto &first = detail::first_node.thread;
#if defined(__x86_64__)
	// the first's record takes the caller's entry stack (this runs on it),
	// the caller's record the first's, so that no two records share one
	const auto first_stack = first.entry_stack;
	first = kept;
	if (&caller != &first) {
		const_cast<Thread &>(caller).entry_stack = first_stack;
	}
	detail::use_entry_stack(first);
#else
	first = kept;
#endif
	first.is_used = true;
	first.kernel_id = ::threads::MAIN;	// the copy's only flow
	first.id = getpid();
	first.interrupted_at = 0;	// QKernel has none for the copy
	for (auto &timer : detail::timers) {	// the original's, as on Linux
		timer = {};
	}
	detail::real_timer = detail::NO_TIMER;
	detail::has_others.store(false, std::memory_order_release);
}

std::uint64_t before_call()
{
	auto &thread = current();
	const auto cycles = __builtin_ia32_rdtsc();
	if (cycles - thread.looked_at < detail::LOOK_CYCLES) {
		return cycles;
	}
	thread.looked_at = cycles;
	const auto time = detail::now();
	if (thread.turn_since == 0) {
		thread.turn_since = time;
	} else if (time - thread.turn_since >= detail::TURN_NANOSECONDS) {
		qos::runtime::rest(0);
		thread.turn_since = detail::now();
	}
	return cycles;
}

void after_call(const std::uint64_t started)
{
	const auto cycles = __builtin_ia32_rdtsc();
	if (cycles - started >= detail::LOOK_CYCLES) {
		auto &thread = current();
		thread.turn_since = detail::now();
		thread.looked_at = cycles;
	}
}

bool prepare_first()
{
#if defined(__x86_64__)
	auto &thread = detail::first();
	if (!detail::has_entry_stack(thread)) {
		return false;
	}
	detail::use_entry_stack(thread);
#endif
	return true;
}

Thread &current()
{
	if (!detail::has_others.load(std::memory_order_acquire)) {
		return detail::first();
	}
	const auto kernel_id = ::threads::self();
	for (auto *node = &detail::first_node; node != nullptr; node = detail::next_of(*node)) {
		if (node->thread.is_used && node->thread.kernel_id == kernel_id) {
			return node->thread;
		}
	}
	return detail::first();	// can't be: every thread that calls has its record
}

Thread *with_id(const std::int32_t id)
{
	detail::first();
	for (auto *node = &detail::first_node; node != nullptr; node = detail::next_of(*node)) {
		if (node->thread.is_used && node->thread.id == id) {
			return &node->thread;
		}
	}
	return nullptr;
}

void lock()
{
	constexpr std::int64_t TOLD_AFTER = 2 * detail::SECOND;
	if (pthread_mutex_trylock(&detail::calls_lock) != 0) {
		if (!tracing::is_on()) {
			pthread_mutex_lock(&detail::calls_lock);
		} else {
			// traced: say who keeps it, once, if that takes long
			const auto start = detail::now();
			bool is_told = false;
			while (pthread_mutex_trylock(&detail::calls_lock) != 0) {
				if (!is_told && detail::now() - start >= TOLD_AFTER) {
					tracing::waits_for_lock(current().id, detail::lock_holder, detail::holder_call);
					is_told = true;
				}
				qos::runtime::rest(1000);
			}
		}
	}
	detail::lock_holder = current().id;
}

void note_call(const std::uintptr_t number)
{
	detail::holder_call = number;
}

void unlock()
{
	pthread_mutex_unlock(&detail::calls_lock);
}

std::int32_t start(const system_calls::Registers &registers, const std::uint64_t flags, const std::uintptr_t stack,
	std::int32_t *const parent_id, std::int32_t *const child_id, const std::uintptr_t tls)
{
	constexpr std::uint64_t SETTLS = 0x80000;		// CLONE_SETTLS
	constexpr std::uint64_t PARENT_SETTID = 0x100000;	// CLONE_PARENT_SETTID
	constexpr std::uint64_t CHILD_CLEARTID = 0x200000;	// CLONE_CHILD_CLEARTID
	constexpr std::uint64_t CHILD_SETTID = 0x1000000;	// CLONE_CHILD_SETTID
	if (stack == 0) {
		return -EINVAL;	// a thread needs a stack of its own
	}
	auto &caller = current();
	detail::first();
	auto *node = detail::free_node();
	if (node == nullptr) {
		return -translation::linux_error(EAGAIN);
	}
	auto &thread = node->thread;
#if defined(__x86_64__)
	if (!detail::has_entry_stack(thread)) {
		return -translation::linux_error(EAGAIN);
	}
	const auto entry_stack = thread.entry_stack;
	thread = Thread{};
	thread.entry_stack = entry_stack;
#else
	thread = Thread{};
#endif
	thread.is_used = true;
	thread.kernel_id = ::threads::FAILED;	// until it says (begin)
	thread.id = ++detail::last_id;
	thread.program_base = (flags & SETTLS) != 0 ? tls : caller.program_base;
	thread.clear_at_end = (flags & CHILD_CLEARTID) != 0 ? child_id : nullptr;
	node->pending.clear();
	auto *start = new detail::Start{&thread, children::frame_of(registers), stack,
		(flags & CHILD_SETTID) != 0 ? child_id : nullptr};
	detail::has_others.store(true, std::memory_order_release);
	pthread_attr_t attributes;
	pthread_attr_init(&attributes);
	pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
	pthread_t handle;
	if (pthread_create(&handle, &attributes, &detail::begin, start) != 0) {
		delete start;
		thread.is_used = false;
		return -translation::linux_error(EAGAIN);
	}
	if ((flags & PARENT_SETTID) != 0 && parent_id != nullptr) {
		*parent_id = thread.id;
	}
	return thread.id;
}

bool end_current()
{
	auto &thread = current();
	if (&thread == &detail::first()) {
		return false;
	}
	if (thread.clear_at_end != nullptr) {
		std::atomic_ref<std::int32_t>{*thread.clear_at_end}.store(0, std::memory_order_release);
		detail::waiting::wake(*reinterpret_cast<const std::uint32_t *>(thread.clear_at_end), detail::waiting::ALL);
	}
	detail::pending_of(thread).clear();
	thread.is_used = false;
	unlock();
	pthread_exit(nullptr);
}

void queue(Thread &thread, const std::uint32_t signal, const std::int32_t code, const std::int32_t timer,
	const std::uintptr_t value)
{
	detail::pending_of(thread).push_back({signal, code, timer, value});
	std::atomic_ref<std::uint32_t>{thread.signal_count}.fetch_add(1, std::memory_order_release);
	detail::waiting::wake(thread.signal_count, detail::waiting::ALL);
}

std::int64_t until_next_timer()
{
	std::int64_t soonest = -1;
	for (const auto &timer : detail::timers) {
		if (timer.is_used && timer.expiry != 0) {
			const auto left = std::max<std::int64_t>(timer.expiry - detail::now(timer.clock), 0);
			soonest = soonest < 0 ? left : std::min(soonest, left);
		}
	}
	return soonest;
}

template <typename Time>
std::int32_t wait_for_signal(const std::uint64_t *set, SignalInformation *into, const Time *timeout)
{
	constexpr clockid_t CLOCK = CLOCK_MONOTONIC;
	constexpr std::uint32_t LONGEST = 0xFFFFFFF0;	// microseconds wait_while takes
	auto &thread = current();
	auto &queued = detail::pending_of(thread);
	const auto end = timeout != nullptr
		? detail::now(CLOCK) + std::int64_t{timeout->seconds} * detail::SECOND + timeout->nanoseconds : -1;
	for (;;) {
		detail::fire_expired();
		const auto found = std::ranges::find_if(queued, [set](const detail::Pending &signal) {
			return detail::is_in(set, signal.signal);
		});
		if (found != queued.end()) {
			const auto signal = *found;
			queued.erase(found);
			if (into != nullptr) {
				*into = SignalInformation{};
				into->signal = static_cast<std::int32_t>(signal.signal);
				into->code = signal.code;
				into->timer = signal.timer;
				into->overrun = signal.code == detail::BY_TIMER ? detail::timers[signal.timer].overrun : 0;
				into->value = signal.value;
			}
			return static_cast<std::int32_t>(signal.signal);
		}
		auto wait = until_next_timer();
		if (end >= 0) {
			const auto left = end - detail::now(CLOCK);
			if (left <= 0) {
				return -translation::linux_error(EAGAIN);
			}
			wait = wait < 0 ? left : std::min(wait, left);
		}
		// 0 is no limit for wait_while: at least a microsecond when there is one
		const auto microseconds = wait < 0 ? 0 : static_cast<std::uint32_t>(std::clamp<std::int64_t>(wait / 1000, 1, LONGEST));
		const auto seen = std::atomic_ref<std::uint32_t>{thread.signal_count}.load(std::memory_order_acquire);
		const Unlocked unlocked;
		detail::waiting::wait_while(thread.signal_count, seen, microseconds);
	}
}

template std::int32_t wait_for_signal(const std::uint64_t *, SignalInformation *, const process::Time32 *);
template std::int32_t wait_for_signal(const std::uint64_t *, SignalInformation *, const process::Time64 *);

std::int32_t signal_mask(const std::uint32_t how, const std::uint64_t *const set, std::uint64_t *const before,
	const std::uintptr_t size)
{
	constexpr std::uint32_t BLOCK = 0, UNBLOCK = 1, SET = 2;
	constexpr std::uint64_t NEVER_BLOCKED = bit_of(9) | bit_of(19);	// SIGKILL, SIGSTOP
	if (size != sizeof(std::uint64_t)) {
		return -EINVAL;
	}
	auto &thread = current();
	const auto was = thread.blocked;
	if (set != nullptr) {
		switch (how) {
		case BLOCK: thread.blocked |= *set; break;
		case UNBLOCK: thread.blocked &= ~*set; break;
		case SET: thread.blocked = *set; break;
		default: return -EINVAL;
		}
		thread.blocked &= ~NEVER_BLOCKED;
	}
	if (before != nullptr) {
		*before = was;
	}
	return 0;
}

Thread &receiver_of(const std::uint32_t signal)
{
	for (auto *node = &detail::first_node; node != nullptr; node = detail::next_of(*node)) {
		if (node->thread.is_used && (node->thread.blocked & bit_of(signal)) == 0) {
			return node->thread;
		}
	}
	return detail::first_node.thread;
}

bool has_deliverable()
{
	detail::fire_expired();
	const auto &thread = current();
	return std::ranges::any_of(detail::pending_of(current()), [&thread](const detail::Pending &signal) {
		return (thread.blocked & bit_of(signal.signal)) == 0 && process::has_handler(signal.signal);
	});
}

void deliver_pending()
{
	if (!std::ranges::any_of(detail::timers, &detail::Timer::is_used)
		&& detail::pending_of(current()).empty()) {
		return;
	}
	detail::fire_expired();
	auto &queued = detail::pending_of(current());
	for (auto signal = queued.begin(); signal != queued.end();) {
		const auto number = signal->signal;
		const bool is_blocked = (current().blocked & bit_of(number)) != 0;
		if (!is_blocked && signal->code == detail::BY_TIMER && !process::has_handler(number)) {
			if (!process::is_ignored(number)) {
				children::act_by_default(number);
			}
			signal = queued.erase(signal);
			continue;
		}
		if (is_blocked || !process::has_handler(number)) {
			++signal;	// blocked, or left for rt_sigtimedwait: it stays queued
			continue;
		}
		queued.erase(signal);
		process::deliver(number);	// without the lock meanwhile
		signal = queued.begin();
	}
}

std::int64_t next_interruption()
{
	std::int64_t next = 0;
	const auto &thread = current();
	for (const auto &timer : detail::timers) {
		if (!timer.is_used || timer.expiry == 0 || timer.event.notify == detail::NOTIFY_NONE
			|| (timer.event.notify == detail::NOTIFY_THREAD && timer.event.thread != thread.id)) {
			continue;
		}
		const auto signal = static_cast<std::uint32_t>(timer.event.signal);
		if ((thread.blocked & bit_of(signal)) != 0 || process::is_ignored(signal)) {
			continue;
		}
		const auto at = timer.clock == CLOCK_MONOTONIC ? timer.expiry
			: std::max<std::int64_t>(detail::now(CLOCK_MONOTONIC) + timer.expiry - detail::now(timer.clock), 1);
		next = next == 0 ? at : std::min(next, at);
	}
	return next;
}

std::int32_t create_timer(const std::uint32_t clock, const SignalEvent *event, std::int32_t *id)
{
	clockid_t own;
	if (!translation::clock(clock, own)) {
		return -EINVAL;
	}
	const auto free = std::ranges::find(detail::timers, false, &detail::Timer::is_used);
	if (free == std::end(detail::timers)) {
		return -translation::linux_error(EAGAIN);
	}
	const auto number = static_cast<std::int32_t>(free - detail::timers);
	*free = detail::Timer{.is_used = true, .clock = own,
		.event = event != nullptr ? *event
			: SignalEvent{static_cast<std::uintptr_t>(number), static_cast<std::int32_t>(detail::ALARM), detail::NOTIFY_SIGNAL, 0},
		.expiry = 0, .interval = 0, .overrun = 0};
	*id = number;
	return 0;
}

std::int32_t set_timer(const std::int32_t id, const std::uint32_t flags, const TimerSetting &setting, TimerSetting *before)
{
	auto *timer = detail::timer_of(id);
	if (timer == nullptr) {
		return -EINVAL;
	}
	if (before != nullptr) {
		get_timer(id, *before);
	}
	const auto value = detail::nanoseconds_of(setting.value);
	timer->interval = detail::nanoseconds_of(setting.interval);
	timer->expiry = value == 0 ? 0 : (flags & detail::ABSOLUTE) != 0 ? value : detail::now(timer->clock) + value;
	timer->expiry = timer->expiry == 0 && value != 0 ? 1 : timer->expiry;	// 0 means not armed
	timer->overrun = 0;
	// whoever waits for a signal reckons with it from now on
	auto *target = timer->event.notify == detail::NOTIFY_THREAD ? with_id(timer->event.thread) : &detail::first();
	if (target != nullptr) {
		detail::waiting::wake(target->signal_count, detail::waiting::ALL);
	}
	return 0;
}

std::int32_t get_timer(const std::int32_t id, TimerSetting &into)
{
	const auto *timer = detail::timer_of(id);
	if (timer == nullptr) {
		return -EINVAL;
	}
	const auto left = timer->expiry == 0 ? 0 : std::max<std::int64_t>(timer->expiry - detail::now(timer->clock), 1);
	into = TimerSetting{detail::time_of(timer->interval), detail::time_of(left)};
	return 0;
}

std::int32_t delete_timer(const std::int32_t id)
{
	auto *timer = detail::timer_of(id);
	if (timer == nullptr) {
		return -EINVAL;
	}
	timer->is_used = false;
	return 0;
}

} // namespace linux_layer::threads

namespace linux_layer::threads::detail {

constexpr std::uint32_t REAL = 0;	// ITIMER_REAL
constexpr std::uint32_t MONOTONIC = 1;	// Linux's CLOCK_MONOTONIC
constexpr long MICROSECONDS = 1000000;

// ITIMER_REAL's timer, made at the first call; NO_TIMER if none is free
std::int32_t real_timer_id()
{
	if (real_timer == NO_TIMER) {
		const SignalEvent alarm{0, static_cast<std::int32_t>(ALARM), NOTIFY_SIGNAL, 0};
		std::int32_t id = NO_TIMER;
		if (create_timer(MONOTONIC, &alarm, &id) == 0) {
			real_timer = id;
		}
	}
	return real_timer;
}

bool is_valid(const long seconds, const long microseconds)
{
	return seconds >= 0 && microseconds >= 0 && microseconds < MICROSECONDS;
}

process::Time time_of(const long seconds, const long microseconds)
{
	return {static_cast<decltype(process::Time::seconds)>(seconds),
		static_cast<decltype(process::Time::nanoseconds)>(microseconds * 1000)};
}

// A timeval's two halves from a time, rounded up to the next microsecond
// (so a timer still armed doesn't read as 0)
void put(const process::Time &time, long &seconds, long &microseconds)
{
	seconds = static_cast<long>(time.seconds);
	microseconds = static_cast<long>((time.nanoseconds + 999) / 1000);
	if (microseconds == MICROSECONDS) {
		++seconds;
		microseconds = 0;
	}
}

IntervalTimer interval_of(const TimerSetting &setting)
{
	IntervalTimer timer{};
	put(setting.interval, timer.interval_seconds, timer.interval_microseconds);
	put(setting.value, timer.value_seconds, timer.value_microseconds);
	return timer;
}

} // namespace linux_layer::threads::detail

namespace linux_layer::threads {

std::int32_t set_interval_timer(const std::uint32_t which, const IntervalTimer *value, IntervalTimer *before)
{
	if (which != detail::REAL) {
		return -EINVAL;
	}
	const IntervalTimer none{};
	const auto &asked = value != nullptr ? *value : none;	// (Linux takes a null value as 0: disarm)
	if (!detail::is_valid(asked.interval_seconds, asked.interval_microseconds)
		|| !detail::is_valid(asked.value_seconds, asked.value_microseconds)) {
		return -EINVAL;
	}
	const auto id = detail::real_timer_id();
	if (id == detail::NO_TIMER) {
		return -translation::linux_error(EAGAIN);
	}
	const TimerSetting setting{detail::time_of(asked.interval_seconds, asked.interval_microseconds),
		detail::time_of(asked.value_seconds, asked.value_microseconds)};
	TimerSetting old{};
	const auto result = set_timer(id, 0, setting, &old);
	if (result == 0 && before != nullptr) {
		*before = detail::interval_of(old);
	}
	return result;
}

std::int32_t get_interval_timer(const std::uint32_t which, IntervalTimer &into)
{
	if (which != detail::REAL) {
		return -EINVAL;
	}
	const auto id = detail::real_timer_id();
	if (id == detail::NO_TIMER) {
		return -translation::linux_error(EAGAIN);
	}
	TimerSetting setting{};
	const auto result = get_timer(id, setting);
	if (result == 0) {
		into = detail::interval_of(setting);
	}
	return result;
}

std::int32_t alarm_after(const std::uint32_t seconds)
{
	const IntervalTimer asked{0, 0, static_cast<long>(seconds), 0};
	IntervalTimer before{};
	if (set_interval_timer(detail::REAL, &asked, &before) != 0) {
		return 0;	// (alarm can't fail on Linux)
	}
	// what was left, to the nearest second, at least 1 while it was armed
	const bool was_armed = before.value_seconds != 0 || before.value_microseconds != 0;
	const auto left = before.value_seconds + (before.value_microseconds >= detail::MICROSECONDS / 2 ? 1 : 0);
	return static_cast<std::int32_t>(was_armed && left == 0 ? 1 : left);
}

} // namespace linux_layer::threads
