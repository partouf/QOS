// libpthread (Output/libpthread.a, -lpthread, -pthread, CMake's
// Threads::Threads): POSIX threads and semaphores (<pthread.h>,
// <semaphore.h>: QOS's, Src/user/compat/posix/include) on QKernel's module
// threads (qos/modules/threads.h). A program that starts no threads
// doesn't link it. A thread runs on a stack allocated here; its record
// (libposix's thread_records.h, which errno and the C library's locks use
// in every program) holds what POSIX keeps per thread. Every lock is a
// word that is changed atomically and waited on in the kernel only when it
// must (libposix's waiting.h).
#include "../posix/threads/thread_records.h"
#include "thread_table.h"
#include "../posix/threads/waiting.h"

#include "qos/modules/threads.h"
#include "qos/runtime/thread_storage.h"
#include "qos/runtime/threads.h"

#include <errno.h>
#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <atomic>
#include <cstdint>
#include <span>

namespace qos::pthread::detail {

namespace thread_records = qos::posix::thread_records;
namespace waiting = qos::posix::waiting;

constexpr std::size_t DEFAULT_STACK_BYTES = 256 * 1024;
constexpr std::int64_t NANOSECONDS_PER_SECOND = 1000000000;
constexpr std::int64_t NANOSECONDS_PER_MICROSECOND = 1000;
constexpr std::uint32_t LONGEST_WAIT_MICROSECONDS = 0xFFFFFFF0;	// below wait_while's 0 = no limit, as uint32
constexpr std::uint32_t WRITER = 0x80000000;	// pthread_rwlock_t::state
constexpr std::uint32_t ONCE_RUNNING = 1;
constexpr std::uint32_t ONCE_DONE = 2;

std::atomic_ref<std::uint32_t> atomic(std::uint32_t &word)
{
	return std::atomic_ref<std::uint32_t>{word};
}

pthread_t handle_of(thread_records::Record &record)
{
	return reinterpret_cast<pthread_t>(&record);
}

thread_records::Record &record_of(const pthread_t thread)
{
	return *reinterpret_cast<thread_records::Record *>(thread);
}

// The keys: whether each is made and its destructor (the values are per thread)
struct Key {
	bool is_made;
	void (*destructor)(void *);
};
constinit Key keys[PTHREAD_KEYS_MAX] = {};
constinit std::uint32_t keys_lock = 0;

bool is_key(const pthread_key_t key)
{
	return key < PTHREAD_KEYS_MAX && keys[key].is_made;
}

// Microseconds from now until deadline on clock into microseconds; false
// if it has passed (or the clock is unknown)
bool microseconds_until(const clockid_t clock, const struct timespec &deadline, std::uint32_t &microseconds)
{
	struct timespec now;
	if (clock_gettime(clock, &now) != 0) {
		return false;
	}
	const auto left = (deadline.tv_sec - now.tv_sec) * NANOSECONDS_PER_SECOND + (deadline.tv_nsec - now.tv_nsec);
	if (left <= 0) {
		return false;
	}
	const auto rounded_up = (left + NANOSECONDS_PER_MICROSECOND - 1) / NANOSECONDS_PER_MICROSECOND;
	microseconds = rounded_up > LONGEST_WAIT_MICROSECONDS ? LONGEST_WAIT_MICROSECONDS
		: static_cast<std::uint32_t>(rounded_up);
	return true;
}

// Run the calling thread's key destructors (PTHREAD_DESTRUCTOR_ITERATIONS
// rounds while values are left)
void run_key_destructors(thread_records::Record &self)
{
	for (int round = 0; round < PTHREAD_DESTRUCTOR_ITERATIONS; ++round) {
		bool did_any = false;
		for (pthread_key_t key = 0; key < PTHREAD_KEYS_MAX; ++key) {
			const auto *value = self.values[key];
			if (value == nullptr || !keys[key].is_made || keys[key].destructor == nullptr) {
				continue;
			}
			self.values[key] = nullptr;
			keys[key].destructor(const_cast<void *>(value));
			did_any = true;
		}
		if (!did_any) {
			return;
		}
	}
}

void free_record(thread_records::Record &record)
{
	thread_table::remove(record);
	if (record.stack_top != 0) {
		(void)::threads::release_stack(record.stack_top);
	}
	free(&record);
}

// Wait in the kernel for its thread to have left its stack, then free it
bool join_kernel_thread(thread_records::Record &record, const bool wait)
{
	std::uint32_t exit_value = 0;
	const std::span<char> value{reinterpret_cast<char *>(&exit_value), sizeof(exit_value)};
	return wait ? ::threads::join(record.kernel_id, value) : ::threads::try_join(record.kernel_id, value);
}

// Free the detached threads that have ended (their stacks are free once
// the kernel says so); the records to free are gathered first, as
// for_each holds the table's lock
void reap_detached()
{
	thread_table::List ended;
	thread_table::for_each([](thread_records::Record &record, void *argument) {
		auto &list = *static_cast<thread_table::List *>(argument);
		// in the list first: once joined, the kernel forgets the thread (no
		// memory for the list: it is reaped another time)
		if (atomic(record.is_detached).load(std::memory_order_acquire) != 0 && list.push(record)
			&& !join_kernel_thread(record, false)) {
			list.pop();
		}
	}, &ended);
	for (std::uint32_t i = 0; i < ended.size(); ++i) {
		free_record(ended[i]);
	}
}

// Where a thread starts (threads::start's entry, its block of thread-local
// storage in use from the start): its record before anything else (errno,
// the C library's locks), then its function, then pthread_exit with what
// it returned
void thread_main(void *const argument)
{
	auto &self = *static_cast<thread_records::Record *>(argument);
	thread_records::become(self);
	pthread_exit(self.start(self.argument));
}

// The mutex's owner check and recursion for the non-NORMAL types; true if
// the caller already holds it (result then set)
bool held_by_caller(pthread_mutex_t *mutex, int &result)
{
	if (mutex->type == PTHREAD_MUTEX_NORMAL
		|| std::atomic_ref<pthread_t>{mutex->owner}.load(std::memory_order_relaxed) != pthread_self()) {
		return false;
	}
	if (mutex->type == PTHREAD_MUTEX_RECURSIVE) {
		++mutex->count;
		result = 0;
	} else {
		result = EDEADLK;
	}
	return true;
}

void take_ownership(pthread_mutex_t *mutex)
{
	if (mutex->type != PTHREAD_MUTEX_NORMAL) {
		std::atomic_ref<pthread_t>{mutex->owner}.store(pthread_self(), std::memory_order_relaxed);
		mutex->count = 1;
	}
}

// One down from the semaphore's value, if it isn't 0
bool try_take(sem_t *semaphore)
{
	auto value = atomic(semaphore->value);
	auto seen = value.load(std::memory_order_relaxed);
	while (seen != 0) {
		if (value.compare_exchange_weak(seen, seen - 1, std::memory_order_acquire)) {
			return true;
		}
	}
	return false;
}

// Wait while the word holds expected, until deadline (nullptr: no limit);
// false once the deadline has passed
bool wait_until(const std::uint32_t &word, const std::uint32_t expected, const clockid_t clock,
	const struct timespec *deadline)
{
	std::uint32_t microseconds = 0;
	if (deadline != nullptr && !microseconds_until(clock, *deadline, microseconds)) {
		return false;
	}
	return waiting::wait_while(word, expected, microseconds) != waiting::Result::TIMED_OUT;
}

} // namespace qos::pthread::detail

namespace detail = qos::pthread::detail;
namespace records = qos::posix::thread_records;
namespace waiting = qos::posix::waiting;
namespace thread_table = qos::pthread::thread_table;

// Threads

int pthread_create(pthread_t *thread, const pthread_attr_t *attributes, void *(*start)(void *), void *argument)
{
	pthread_attr_t defaults;
	pthread_attr_init(&defaults);
	const auto &chosen = attributes != nullptr ? *attributes : defaults;
	detail::reap_detached();
	auto *record = static_cast<records::Record *>(calloc(1, sizeof(records::Record)));
	// the kernel's: an unmapped page below it, so an overflow faults
	const auto stack_top = record != nullptr ? ::threads::allocate_stack(chosen.stack_size) : 0;
	if (stack_top == 0) {
		free(record);
		return EAGAIN;
	}
	record->start = start;
	record->argument = argument;
	// its block of thread-local storage at the top of its stack, the stack below it
	const auto block = qos::runtime::thread_storage::make(stack_top);
	record->stack_top = stack_top;
	record->thread_pointer = block.thread_pointer;
	record->is_detached = chosen.detach_state == PTHREAD_CREATE_DETACHED ? 1 : 0;
	if (!thread_table::add(*record)) {
		(void)::threads::release_stack(stack_top);
		free(record);
		return EAGAIN;
	}
	const auto id = qos::runtime::threads::start(&detail::thread_main, record, block,
		{static_cast<::threads::Work>(chosen.work), static_cast<::threads::SharedMemory>(chosen.shared_memory),
			static_cast<::threads::IfUnmet>(chosen.if_unmet)});
	if (!id) {
		detail::free_record(*record);
		return EAGAIN;
	}
	// only pthread_join and the reaper read it (the thread itself never does)
	std::atomic_ref<std::uint32_t>{record->kernel_id}.store(*id, std::memory_order_release);
	*thread = detail::handle_of(*record);
	return 0;
}

int pthread_join(const pthread_t thread, void **result)
{
	if (thread == pthread_self()) {
		return EDEADLK;
	}
	if (!thread_table::is_known(thread) || thread == detail::handle_of(records::main_thread())) {
		return ESRCH;
	}
	auto &record = detail::record_of(thread);
	if (detail::atomic(record.is_detached).load(std::memory_order_acquire) != 0) {
		return EINVAL;
	}
	// kernel_id is set by pthread_create right after the start: a thread
	// created by another thread may be joined before that store is seen
	while (std::atomic_ref<std::uint32_t>{record.kernel_id}.load(std::memory_order_acquire) == 0) {
		sched_yield();
	}
	if (!detail::join_kernel_thread(record, true)) {
		return ESRCH;	// joined by another thread meanwhile
	}
	if (result != nullptr) {
		*result = record.result;
	}
	detail::free_record(record);
	detail::reap_detached();
	return 0;
}

int pthread_detach(const pthread_t thread)
{
	if (!thread_table::is_known(thread)) {
		return ESRCH;
	}
	auto &record = detail::record_of(thread);
	if (&record == &records::main_thread()) {
		return 0;	// its end ends the program anyway
	}
	auto expected = 0u;
	if (!detail::atomic(record.is_detached).compare_exchange_strong(expected, 1u, std::memory_order_acq_rel)) {
		return EINVAL;
	}
	detail::reap_detached();
	return 0;
}

pthread_t pthread_self()
{
	return detail::handle_of(records::current());
}

int pthread_equal(const pthread_t a, const pthread_t b)
{
	return a == b;
}

int pthread_main_np()
{
	return &records::current() == &records::main_thread() ? 1 : 0;
}

// The main thread: POSIX lets the program go on until its last thread
// ends, so it waits for the others (detached ones too), then exits
void pthread_exit(void *result)
{
	auto &self = records::current();
	self.result = result;
	detail::run_key_destructors(self);
	if (&self == &records::main_thread()) {
		thread_table::List left;
		for (;;) {
			left.clear();
			thread_table::for_each([](records::Record &record, void *argument) {
				static_cast<void>(static_cast<thread_table::List *>(argument)->push(record));	// no memory: the next round
			}, &left);
			if (left.size() == 0) {
				break;
			}
			for (std::uint32_t i = 0; i < left.size(); ++i) {
				detail::join_kernel_thread(left[i], true);
				detail::free_record(left[i]);
			}
		}
		exit(0);
	}
	detail::atomic(self.has_exited).store(1, std::memory_order_release);
	::threads::exit(0);
	__builtin_unreachable();
}

// Attributes

int pthread_attr_init(pthread_attr_t *attributes)
{
	// a shared core: a core of its own only for a thread that asks, short-lived
	// work that waits until one is free (HEAVY, WAIT; Docs/Threads.md)
	*attributes = {PTHREAD_CREATE_JOINABLE, detail::DEFAULT_STACK_BYTES, PTHREAD_WORK_LIGHT,
		PTHREAD_SHARED_MEMORY_RARELY, PTHREAD_IF_UNMET_START_ANYWAY};
	return 0;
}

int pthread_attr_destroy(pthread_attr_t *)
{
	return 0;
}

int pthread_attr_setdetachstate(pthread_attr_t *attributes, const int state)
{
	if (state != PTHREAD_CREATE_JOINABLE && state != PTHREAD_CREATE_DETACHED) {
		return EINVAL;
	}
	attributes->detach_state = state;
	return 0;
}

int pthread_attr_getdetachstate(const pthread_attr_t *attributes, int *state)
{
	*state = attributes->detach_state;
	return 0;
}

int pthread_attr_setstacksize(pthread_attr_t *attributes, const size_t size)
{
	if (size < PTHREAD_STACK_MIN || size > ::threads::MAX_STACK) {
		return EINVAL;
	}
	attributes->stack_size = size;
	return 0;
}

int pthread_attr_getstacksize(const pthread_attr_t *attributes, size_t *size)
{
	*size = attributes->stack_size;
	return 0;
}

int pthread_attr_setplacement_np(pthread_attr_t *attributes, const unsigned int work, const unsigned int shared_memory,
	const unsigned int if_unmet)
{
	if (work > PTHREAD_WORK_HEAVY || shared_memory > PTHREAD_SHARED_MEMORY_OFTEN || if_unmet > PTHREAD_IF_UNMET_FAIL) {
		return EINVAL;
	}
	attributes->work = work;
	attributes->shared_memory = shared_memory;
	attributes->if_unmet = if_unmet;
	return 0;
}

int pthread_attr_getplacement_np(const pthread_attr_t *attributes, unsigned int *work, unsigned int *shared_memory,
	unsigned int *if_unmet)
{
	*work = attributes->work;
	*shared_memory = attributes->shared_memory;
	*if_unmet = attributes->if_unmet;
	return 0;
}

// Mutexes

int pthread_mutexattr_init(pthread_mutexattr_t *attributes)
{
	attributes->type = PTHREAD_MUTEX_DEFAULT;
	return 0;
}

int pthread_mutexattr_destroy(pthread_mutexattr_t *)
{
	return 0;
}

int pthread_mutexattr_settype(pthread_mutexattr_t *attributes, const int type)
{
	if (type != PTHREAD_MUTEX_NORMAL && type != PTHREAD_MUTEX_RECURSIVE && type != PTHREAD_MUTEX_ERRORCHECK) {
		return EINVAL;
	}
	attributes->type = type;
	return 0;
}

int pthread_mutexattr_gettype(const pthread_mutexattr_t *attributes, int *type)
{
	*type = attributes->type;
	return 0;
}

int pthread_mutex_init(pthread_mutex_t *mutex, const pthread_mutexattr_t *attributes)
{
	*mutex = {attributes != nullptr ? attributes->type : PTHREAD_MUTEX_DEFAULT, 0, 0, 0};
	return 0;
}

int pthread_mutex_destroy(pthread_mutex_t *mutex)
{
	return detail::atomic(mutex->state).load(std::memory_order_relaxed) != 0 ? EBUSY : 0;
}

int pthread_mutex_lock(pthread_mutex_t *mutex)
{
	int result = 0;
	if (detail::held_by_caller(mutex, result)) {
		return result;
	}
	waiting::lock(mutex->state);
	detail::take_ownership(mutex);
	return 0;
}

// As waiting::lock, with the kernel wait ended at the deadline
int pthread_mutex_timedlock(pthread_mutex_t *__restrict mutex, const struct timespec *__restrict deadline)
{
	constexpr std::uint32_t CONTENDED = 2;	// waiting.cpp's: held, someone may wait
	int result = 0;
	if (detail::held_by_caller(mutex, result)) {
		return result;
	}
	auto state = detail::atomic(mutex->state);
	auto seen = 0u;
	if (!state.compare_exchange_strong(seen, 1u, std::memory_order_acquire)) {
		if (seen != CONTENDED) {
			seen = state.exchange(CONTENDED, std::memory_order_acquire);
		}
		while (seen != 0) {
			if (!detail::wait_until(mutex->state, CONTENDED, CLOCK_REALTIME, deadline)) {
				return ETIMEDOUT;
			}
			seen = state.exchange(CONTENDED, std::memory_order_acquire);
		}
	}
	detail::take_ownership(mutex);
	return 0;
}

int pthread_mutex_trylock(pthread_mutex_t *mutex)
{
	int result = 0;
	if (detail::held_by_caller(mutex, result)) {
		return result == EDEADLK ? EBUSY : result;
	}
	if (!waiting::try_lock(mutex->state)) {
		return EBUSY;
	}
	detail::take_ownership(mutex);
	return 0;
}

int pthread_mutex_unlock(pthread_mutex_t *mutex)
{
	if (mutex->type != PTHREAD_MUTEX_NORMAL) {
		if (std::atomic_ref<pthread_t>{mutex->owner}.load(std::memory_order_relaxed) != pthread_self()) {
			return EPERM;
		}
		if (--mutex->count != 0) {
			return 0;	// recursive, still held
		}
		std::atomic_ref<pthread_t>{mutex->owner}.store(0, std::memory_order_relaxed);
	}
	return waiting::unlock(mutex->state) ? 0 : EPERM;
}

// Conditions: a sequence number that every signal changes; a waiter
// waits while it still holds the value it saw before letting the mutex go

int pthread_condattr_init(pthread_condattr_t *attributes)
{
	attributes->clock = CLOCK_REALTIME;
	return 0;
}

int pthread_condattr_destroy(pthread_condattr_t *)
{
	return 0;
}

int pthread_condattr_setclock(pthread_condattr_t *attributes, const clockid_t clock)
{
	if (clock != CLOCK_REALTIME && clock != CLOCK_MONOTONIC) {
		return EINVAL;
	}
	attributes->clock = clock;
	return 0;
}

int pthread_cond_init(pthread_cond_t *condition, const pthread_condattr_t *attributes)
{
	*condition = {attributes != nullptr ? attributes->clock : CLOCK_REALTIME, 0};
	return 0;
}

int pthread_cond_destroy(pthread_cond_t *)
{
	return 0;
}

int pthread_cond_timedwait(pthread_cond_t *__restrict condition, pthread_mutex_t *__restrict mutex,
	const struct timespec *__restrict deadline)
{
	auto &sequence = condition->sequence;
	const auto seen = detail::atomic(sequence).load(std::memory_order_acquire);
	const auto count = mutex->count;	// a recursive mutex is let go entirely, and taken back as it was
	if (mutex->type == PTHREAD_MUTEX_RECURSIVE) {
		mutex->count = 1;
	}
	const auto unlocked = pthread_mutex_unlock(mutex);
	if (unlocked != 0) {
		return unlocked;
	}
	const bool in_time = detail::wait_until(sequence, seen, condition->clock, deadline);
	pthread_mutex_lock(mutex);
	if (mutex->type == PTHREAD_MUTEX_RECURSIVE) {
		mutex->count = count;
	}
	return in_time ? 0 : ETIMEDOUT;
}

int pthread_cond_wait(pthread_cond_t *__restrict condition, pthread_mutex_t *__restrict mutex)
{
	return pthread_cond_timedwait(condition, mutex, nullptr);
}

int pthread_cond_signal(pthread_cond_t *condition)
{
	auto &sequence = condition->sequence;
	detail::atomic(sequence).fetch_add(1, std::memory_order_acq_rel);
	waiting::wake(sequence, 1);
	return 0;
}

int pthread_cond_broadcast(pthread_cond_t *condition)
{
	auto &sequence = condition->sequence;
	detail::atomic(sequence).fetch_add(1, std::memory_order_acq_rel);
	waiting::wake(sequence, waiting::ALL);
	return 0;
}

// Read-write locks: one word, readers counted, WRITER set by the one
// writer; whoever can't go on waits while the word is as it saw it

int pthread_rwlock_init(pthread_rwlock_t *__restrict lock, const pthread_rwlockattr_t *__restrict)
{
	*lock = {0, 0};
	return 0;
}

int pthread_rwlock_destroy(pthread_rwlock_t *lock)
{
	return detail::atomic(lock->state).load(std::memory_order_relaxed) != 0 ? EBUSY : 0;
}

int pthread_rwlock_tryrdlock(pthread_rwlock_t *lock)
{
	auto state = detail::atomic(lock->state);
	auto seen = state.load(std::memory_order_relaxed);
	while ((seen & detail::WRITER) == 0) {
		if (state.compare_exchange_weak(seen, seen + 1, std::memory_order_acquire)) {
			return 0;
		}
	}
	return std::atomic_ref<pthread_t>{lock->writer}.load(std::memory_order_relaxed) == pthread_self() ? EDEADLK : EBUSY;
}

int pthread_rwlock_rdlock(pthread_rwlock_t *lock)
{
	for (;;) {
		const auto result = pthread_rwlock_tryrdlock(lock);
		if (result != EBUSY) {
			return result;
		}
		const auto seen = detail::atomic(lock->state).load(std::memory_order_relaxed);
		if ((seen & detail::WRITER) != 0) {
			waiting::wait_while(lock->state, seen);
		}
	}
}

int pthread_rwlock_trywrlock(pthread_rwlock_t *lock)
{
	auto expected = 0u;
	if (detail::atomic(lock->state).compare_exchange_strong(expected, detail::WRITER, std::memory_order_acquire)) {
		std::atomic_ref<pthread_t>{lock->writer}.store(pthread_self(), std::memory_order_relaxed);
		return 0;
	}
	return std::atomic_ref<pthread_t>{lock->writer}.load(std::memory_order_relaxed) == pthread_self() ? EDEADLK : EBUSY;
}

int pthread_rwlock_wrlock(pthread_rwlock_t *lock)
{
	for (;;) {
		const auto result = pthread_rwlock_trywrlock(lock);
		if (result != EBUSY) {
			return result;
		}
		const auto seen = detail::atomic(lock->state).load(std::memory_order_relaxed);
		if (seen != 0) {
			waiting::wait_while(lock->state, seen);
		}
	}
}

int pthread_rwlock_unlock(pthread_rwlock_t *lock)
{
	auto state = detail::atomic(lock->state);
	const auto seen = state.load(std::memory_order_relaxed);
	if ((seen & detail::WRITER) != 0) {
		if (std::atomic_ref<pthread_t>{lock->writer}.load(std::memory_order_relaxed) != pthread_self()) {
			return EPERM;
		}
		std::atomic_ref<pthread_t>{lock->writer}.store(0, std::memory_order_relaxed);
		state.store(0, std::memory_order_release);
	} else if (seen == 0) {
		return EPERM;
	} else if (state.fetch_sub(1, std::memory_order_release) != 1) {
		return 0;	// other readers still hold it: nobody waits for that
	}
	waiting::wake(lock->state, waiting::ALL);
	return 0;
}

// Once: the first caller runs it, the others wait until it has

int pthread_once(pthread_once_t *once, void (*function)())
{
	auto &word = once->state;
	auto state = detail::atomic(word);
	auto seen = 0u;
	if (state.compare_exchange_strong(seen, detail::ONCE_RUNNING, std::memory_order_acquire)) {
		function();
		state.store(detail::ONCE_DONE, std::memory_order_release);
		waiting::wake(word, waiting::ALL);
		return 0;
	}
	while (state.load(std::memory_order_acquire) == detail::ONCE_RUNNING) {
		waiting::wait_while(word, detail::ONCE_RUNNING);
	}
	return 0;
}

// Keys: the table here, each thread's values in its record

int pthread_key_create(pthread_key_t *key, void (*destructor)(void *))
{
	const waiting::Hold hold{detail::keys_lock};
	for (pthread_key_t i = 0; i < PTHREAD_KEYS_MAX; ++i) {
		if (detail::keys[i].is_made) {
			continue;
		}
		detail::keys[i] = {true, destructor};
		// a key used before (and deleted) starts out empty in every thread
		records::main_thread().values[i] = nullptr;
		thread_table::for_each([](records::Record &record, void *argument) {
			record.values[*static_cast<pthread_key_t *>(argument)] = nullptr;
		}, &i);
		*key = i;
		return 0;
	}
	return EAGAIN;
}

int pthread_key_delete(const pthread_key_t key)
{
	const waiting::Hold hold{detail::keys_lock};
	if (!detail::is_key(key)) {
		return EINVAL;
	}
	detail::keys[key] = {};
	return 0;
}

void *pthread_getspecific(const pthread_key_t key)
{
	return key < PTHREAD_KEYS_MAX ? const_cast<void *>(records::current().values[key]) : nullptr;
}

int pthread_setspecific(const pthread_key_t key, const void *value)
{
	if (!detail::is_key(key)) {
		return EINVAL;
	}
	records::current().values[key] = value;
	return 0;
}

// Barriers: the last to arrive starts a new generation and wakes the rest

int pthread_barrier_init(pthread_barrier_t *__restrict barrier, const pthread_barrierattr_t *__restrict,
	const unsigned int count)
{
	if (count == 0) {
		return EINVAL;
	}
	*barrier = {count, 0, 0};
	return 0;
}

int pthread_barrier_destroy(pthread_barrier_t *)
{
	return 0;
}

int pthread_barrier_wait(pthread_barrier_t *barrier)
{
	auto &generation_word = barrier->generation;
	const auto generation = detail::atomic(generation_word).load(std::memory_order_acquire);
	if (detail::atomic(barrier->arrived).fetch_add(1, std::memory_order_acq_rel) + 1 == barrier->count) {
		detail::atomic(barrier->arrived).store(0, std::memory_order_relaxed);
		detail::atomic(generation_word).fetch_add(1, std::memory_order_release);
		waiting::wake(generation_word, waiting::ALL);
		return PTHREAD_BARRIER_SERIAL_THREAD;
	}
	while (detail::atomic(generation_word).load(std::memory_order_acquire) == generation) {
		waiting::wait_while(generation_word, generation);
	}
	return 0;
}

// Scheduling and names

int pthread_getschedparam(const pthread_t thread, int *__restrict policy, struct sched_param *__restrict parameters)
{
	if (!thread_table::is_known(thread)) {
		return ESRCH;
	}
	*policy = SCHED_OTHER;
	parameters->sched_priority = 0;
	return 0;
}

int pthread_setschedparam(const pthread_t thread, const int policy, const struct sched_param *parameters)
{
	if (!thread_table::is_known(thread)) {
		return ESRCH;
	}
	return policy == SCHED_OTHER && parameters->sched_priority == 0 ? 0 : EPERM;
}

int pthread_setname_np(const pthread_t thread, const char *name)
{
	if (!thread_table::is_known(thread)) {
		return ESRCH;
	}
	auto &record = detail::record_of(thread);
	const auto length = strlen(name);
	if (length >= sizeof(record.name)) {
		return ERANGE;
	}
	memcpy(record.name, name, length + 1);
	return 0;
}

int pthread_getname_np(const pthread_t thread, char *name, const size_t size)
{
	if (!thread_table::is_known(thread)) {
		return ESRCH;
	}
	const auto &record = detail::record_of(thread);
	const auto length = strlen(record.name);
	if (length >= size) {
		return ERANGE;
	}
	memcpy(name, record.name, length + 1);
	return 0;
}

// pthread_atfork's handlers, in the order given (fork: libposix's
// process/fork.cpp calls them through the two functions below)
namespace qos::pthread::fork_handlers {

struct Handlers {
	void (*prepare)();
	void (*parent)();
	void (*child)();
};
constinit Handlers *given = nullptr;	// malloc'd (libpthread is for C programs too)
constinit std::uint32_t count = 0;
constinit std::uint32_t capacity = 0;

} // namespace qos::pthread::fork_handlers

int pthread_atfork(void (*prepare)(), void (*parent)(), void (*child)())
{
	namespace handlers = qos::pthread::fork_handlers;
	if (handlers::count == handlers::capacity) {
		const auto more = handlers::capacity == 0 ? 4 : handlers::capacity * 2;
		auto *larger = static_cast<handlers::Handlers *>(realloc(handlers::given, more * sizeof(handlers::Handlers)));
		if (larger == nullptr) {
			return ENOMEM;
		}
		handlers::given = larger;
		handlers::capacity = more;
	}
	handlers::given[handlers::count++] = {prepare, parent, child};
	return 0;
}

// Before fork makes a copy: the prepare handlers, the last given first
extern "C" void qos_pthread_before_fork()
{
	namespace handlers = qos::pthread::fork_handlers;
	for (auto i = handlers::count; i-- > 0;) {
		if (handlers::given[i].prepare != nullptr) {
			handlers::given[i].prepare();
		}
	}
}

// After it, in the original (also when it failed) or in the copy: there
// the calling thread is the only one (its record in the table alone, with
// the copy's thread id); then the parent or child handlers, in order
extern "C" void qos_pthread_after_fork(const int is_copy)
{
	namespace handlers = qos::pthread::fork_handlers;
	if (is_copy != 0) {
		auto &record = qos::posix::thread_records::current();
		record.kernel_id = threads::MAIN;
		qos::pthread::thread_table::keep_only(record);
	}
	for (std::uint32_t i = 0; i < handlers::count; ++i) {
		const auto handler = is_copy != 0 ? handlers::given[i].child : handlers::given[i].parent;
		if (handler != nullptr) {
			handler();
		}
	}
}

int pthread_sigmask(const int how, const sigset_t *__restrict set, sigset_t *__restrict old)
{
	return sigprocmask(how, set, old) == 0 ? 0 : errno;
}

// Semaphores: the value, waited on at 0

int sem_init(sem_t *semaphore, const int shared, const unsigned int value)
{
	if (shared != 0 || value > SEM_VALUE_MAX) {
		errno = shared != 0 ? ENOSYS : EINVAL;
		return -1;
	}
	semaphore->value = value;
	return 0;
}

int sem_destroy(sem_t *)
{
	return 0;
}

int sem_post(sem_t *semaphore)
{
	auto value = detail::atomic(semaphore->value);
	auto seen = value.load(std::memory_order_relaxed);
	do {
		if (seen == SEM_VALUE_MAX) {
			errno = EOVERFLOW;
			return -1;
		}
	} while (!value.compare_exchange_weak(seen, seen + 1, std::memory_order_release));
	waiting::wake(semaphore->value, 1);
	return 0;
}

int sem_trywait(sem_t *semaphore)
{
	if (detail::try_take(semaphore)) {
		return 0;
	}
	errno = EAGAIN;
	return -1;
}

int sem_timedwait(sem_t *__restrict semaphore, const struct timespec *__restrict deadline)
{
	for (;;) {
		if (detail::try_take(semaphore)) {
			return 0;
		}
		if (!detail::wait_until(semaphore->value, 0, CLOCK_REALTIME, deadline)) {
			errno = ETIMEDOUT;
			return -1;
		}
	}
}

int sem_wait(sem_t *semaphore)
{
	return sem_timedwait(semaphore, nullptr);
}

int sem_getvalue(sem_t *__restrict semaphore, int *__restrict value)
{
	*value = static_cast<int>(detail::atomic(semaphore->value).load(std::memory_order_relaxed));
	return 0;
}
