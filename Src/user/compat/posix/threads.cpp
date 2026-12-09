// POSIX threads and semaphores for a program with one thread
// (<pthread.h>, <semaphore.h>: QOS's, Src/user/compat/posix/include): no thread can be
// started, and everything that coordinates threads works as it does with
// only one. What would wait for another thread forever (a mutex or lock
// the thread holds, a semaphore at 0, joining) fails instead; a condition
// variable wakes at once (a spurious wakeup) or, timed, at its deadline.
#include "descriptors.h"

#include <errno.h>
#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <cstdint>

namespace qos::posix::threads::detail {

constexpr pthread_t ONLY_THREAD = 1;
constexpr std::int64_t NANOSECONDS_PER_SECOND = 1000000000;

// The keys' values (one thread: one value per key) and whether a key is made
struct Key {
	bool is_made;
	const void *value;
	void (*destructor)(void *);
};

Key keys[PTHREAD_KEYS_MAX];

char name[16];	// pthread_setname_np's (Linux's limit: 16 with the '\0')

bool is_key(const pthread_key_t key)
{
	return key < PTHREAD_KEYS_MAX && keys[key].is_made;
}

std::int64_t nanoseconds_of(const struct timespec &time)
{
	return time.tv_sec * NANOSECONDS_PER_SECOND + time.tv_nsec;
}

} // namespace qos::posix::threads::detail

int pthread_create(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *)
{
	return EAGAIN;
}

// No other thread to join or detach
int pthread_join(pthread_t thread, void **)
{
	return thread == qos::posix::threads::detail::ONLY_THREAD ? EDEADLK : ESRCH;
}

int pthread_detach(pthread_t thread)
{
	return thread == qos::posix::threads::detail::ONLY_THREAD ? 0 : ESRCH;
}

pthread_t pthread_self()
{
	return qos::posix::threads::detail::ONLY_THREAD;
}

int pthread_equal(const pthread_t a, const pthread_t b)
{
	return a == b;
}

// The only thread ending ends the program, as POSIX has it for the last one
void pthread_exit(void *)
{
	exit(0);
}

int pthread_attr_init(pthread_attr_t *attributes)
{
	*attributes = {PTHREAD_CREATE_JOINABLE, 0};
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
	if (size < PTHREAD_STACK_MIN) {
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
	*mutex = {attributes != nullptr ? attributes->type : PTHREAD_MUTEX_DEFAULT, 0};
	return 0;
}

int pthread_mutex_destroy(pthread_mutex_t *mutex)
{
	return mutex->locks != 0 ? EBUSY : 0;
}

// Held already: a recursive mutex counts, any other would wait for itself
int pthread_mutex_lock(pthread_mutex_t *mutex)
{
	if (mutex->locks != 0 && mutex->type != PTHREAD_MUTEX_RECURSIVE) {
		return EDEADLK;
	}
	++mutex->locks;
	return 0;
}

int pthread_mutex_trylock(pthread_mutex_t *mutex)
{
	if (mutex->locks != 0 && mutex->type != PTHREAD_MUTEX_RECURSIVE) {
		return EBUSY;
	}
	++mutex->locks;
	return 0;
}

int pthread_mutex_unlock(pthread_mutex_t *mutex)
{
	if (mutex->locks == 0) {
		return EPERM;
	}
	--mutex->locks;
	return 0;
}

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
	condition->clock = attributes != nullptr ? attributes->clock : CLOCK_REALTIME;
	return 0;
}

int pthread_cond_destroy(pthread_cond_t *)
{
	return 0;
}

// Nobody else can signal: a spurious wakeup, the mutex still held
int pthread_cond_wait(pthread_cond_t *__restrict, pthread_mutex_t *__restrict mutex)
{
	return mutex->locks == 0 ? EPERM : 0;
}

// Nobody else can signal: the deadline, waited for (nanosleep)
int pthread_cond_timedwait(pthread_cond_t *__restrict condition, pthread_mutex_t *__restrict mutex,
	const struct timespec *__restrict deadline)
{
	namespace detail = qos::posix::threads::detail;
	if (mutex->locks == 0) {
		return EPERM;
	}
	struct timespec now;
	if (clock_gettime(condition->clock, &now) != 0) {
		return EINVAL;
	}
	const auto left = detail::nanoseconds_of(*deadline) - detail::nanoseconds_of(now);
	if (left > 0) {
		const struct timespec rest{static_cast<time_t>(left / detail::NANOSECONDS_PER_SECOND),
			static_cast<long>(left % detail::NANOSECONDS_PER_SECOND)};
		nanosleep(&rest, nullptr);
	}
	return ETIMEDOUT;
}

int pthread_cond_signal(pthread_cond_t *)
{
	return 0;
}

int pthread_cond_broadcast(pthread_cond_t *)
{
	return 0;
}

int pthread_rwlock_init(pthread_rwlock_t *__restrict lock, const pthread_rwlockattr_t *__restrict)
{
	*lock = {0, 0};
	return 0;
}

int pthread_rwlock_destroy(pthread_rwlock_t *lock)
{
	return lock->readers != 0 || lock->writer != 0 ? EBUSY : 0;
}

int pthread_rwlock_rdlock(pthread_rwlock_t *lock)
{
	if (lock->writer != 0) {
		return EDEADLK;
	}
	++lock->readers;
	return 0;
}

int pthread_rwlock_tryrdlock(pthread_rwlock_t *lock)
{
	if (lock->writer != 0) {
		return EBUSY;
	}
	++lock->readers;
	return 0;
}

int pthread_rwlock_wrlock(pthread_rwlock_t *lock)
{
	if (lock->writer != 0 || lock->readers != 0) {
		return EDEADLK;
	}
	lock->writer = 1;
	return 0;
}

int pthread_rwlock_trywrlock(pthread_rwlock_t *lock)
{
	if (lock->writer != 0 || lock->readers != 0) {
		return EBUSY;
	}
	lock->writer = 1;
	return 0;
}

int pthread_rwlock_unlock(pthread_rwlock_t *lock)
{
	if (lock->writer != 0) {
		lock->writer = 0;
		return 0;
	}
	if (lock->readers == 0) {
		return EPERM;
	}
	--lock->readers;
	return 0;
}

int pthread_once(pthread_once_t *once, void (*function)())
{
	if (once->is_done == 0) {
		once->is_done = 1;
		function();
	}
	return 0;
}

int pthread_key_create(pthread_key_t *key, void (*destructor)(void *))
{
	namespace detail = qos::posix::threads::detail;
	for (pthread_key_t i = 0; i < PTHREAD_KEYS_MAX; ++i) {
		if (!detail::keys[i].is_made) {
			detail::keys[i] = {true, nullptr, destructor};
			*key = i;
			return 0;
		}
	}
	return EAGAIN;
}

int pthread_key_delete(const pthread_key_t key)
{
	namespace detail = qos::posix::threads::detail;
	if (!detail::is_key(key)) {
		return EINVAL;
	}
	detail::keys[key] = {};
	return 0;
}

void *pthread_getspecific(const pthread_key_t key)
{
	namespace detail = qos::posix::threads::detail;
	return detail::is_key(key) ? const_cast<void *>(detail::keys[key].value) : nullptr;
}

int pthread_setspecific(const pthread_key_t key, const void *value)
{
	namespace detail = qos::posix::threads::detail;
	if (!detail::is_key(key)) {
		return EINVAL;
	}
	detail::keys[key].value = value;
	return 0;
}

// One thread can only pass a barrier for one
int pthread_barrier_init(pthread_barrier_t *__restrict barrier, const pthread_barrierattr_t *__restrict,
	const unsigned int count)
{
	if (count == 0) {
		return EINVAL;
	}
	barrier->count = count;
	return 0;
}

int pthread_barrier_destroy(pthread_barrier_t *)
{
	return 0;
}

int pthread_barrier_wait(pthread_barrier_t *barrier)
{
	return barrier->count == 1 ? PTHREAD_BARRIER_SERIAL_THREAD : EDEADLK;
}

int pthread_getschedparam(const pthread_t thread, int *__restrict policy, struct sched_param *__restrict parameters)
{
	if (thread != qos::posix::threads::detail::ONLY_THREAD) {
		return ESRCH;
	}
	*policy = SCHED_OTHER;
	parameters->sched_priority = 0;
	return 0;
}

int pthread_setschedparam(const pthread_t thread, const int policy, const struct sched_param *parameters)
{
	if (thread != qos::posix::threads::detail::ONLY_THREAD) {
		return ESRCH;
	}
	return policy == SCHED_OTHER && parameters->sched_priority == 0 ? 0 : EPERM;
}

int pthread_setname_np(const pthread_t thread, const char *name)
{
	namespace detail = qos::posix::threads::detail;
	if (thread != detail::ONLY_THREAD) {
		return ESRCH;
	}
	const auto length = strlen(name);
	if (length >= sizeof(detail::name)) {
		return ERANGE;
	}
	memcpy(detail::name, name, length + 1);
	return 0;
}

int pthread_getname_np(const pthread_t thread, char *name, const size_t size)
{
	namespace detail = qos::posix::threads::detail;
	if (thread != detail::ONLY_THREAD) {
		return ESRCH;
	}
	const auto length = strlen(detail::name);
	if (length >= size) {
		return ERANGE;
	}
	memcpy(name, detail::name, length + 1);
	return 0;
}

int pthread_atfork(void (*)(), void (*)(), void (*)())
{
	return 0;
}

int pthread_sigmask(const int how, const sigset_t *__restrict set, sigset_t *__restrict old)
{
	return sigprocmask(how, set, old) == 0 ? 0 : errno;
}

int sem_init(sem_t *semaphore, const int shared, const unsigned int value)
{
	if (shared != 0 || value > SEM_VALUE_MAX) {
		return qos::posix::descriptors::failed(shared != 0 ? ENOSYS : EINVAL);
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
	if (semaphore->value == SEM_VALUE_MAX) {
		return qos::posix::descriptors::failed(EOVERFLOW);
	}
	++semaphore->value;
	return 0;
}

int sem_wait(sem_t *semaphore)
{
	if (semaphore->value == 0) {
		return qos::posix::descriptors::failed(EDEADLK);
	}
	--semaphore->value;
	return 0;
}

int sem_trywait(sem_t *semaphore)
{
	if (semaphore->value == 0) {
		return qos::posix::descriptors::failed(EAGAIN);
	}
	--semaphore->value;
	return 0;
}

int sem_timedwait(sem_t *__restrict semaphore, const struct timespec *__restrict)
{
	if (semaphore->value == 0) {
		return qos::posix::descriptors::failed(ETIMEDOUT);
	}
	--semaphore->value;
	return 0;
}

int sem_getvalue(sem_t *__restrict semaphore, int *__restrict value)
{
	*value = static_cast<int>(semaphore->value);
	return 0;
}
