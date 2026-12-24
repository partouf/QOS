// QOS: <pthread.h>: POSIX threads for programs (libpthread, -lpthread or
// CMake's Threads::Threads: Src/user/compat/pthread), on QKernel's module threads
// (qos/modules/threads.h, Docs/Threads.md). A thread is a kernel thread of
// the program, placed by the kernel (by default a core of its own if one is
// free, else beside other work: pthread_attr_setplacement_np says otherwise).
// Mutexes, conditions, read-write locks, once, barriers and semaphores wait
// in the kernel (threads::wait_while) only when they must: the uncontended
// path is an atomic operation. errno is per thread (thread-local). Not
// (yet): exit() from a thread other than the main
// one ends only that thread; pthread_cancel, pthread_kill, per-thread
// signal masks.
#ifndef QOS_PTHREAD_H
#define QOS_PTHREAD_H

#include <sched.h>
#include <signal.h>
#include <sys/cdefs.h>
#include <sys/types.h>
#include <time.h>

_BEGIN_STD_C

typedef unsigned long pthread_t;	// the thread's record in libposix

typedef struct {
	int detach_state;
	size_t stack_size;
	unsigned int work;		// pthread_attr_setplacement_np's (threads::Work, ...)
	unsigned int shared_memory;
	unsigned int if_unmet;
} pthread_attr_t;

// The words the locks wait on (threads::wait_while) are unsigned ints, only
// changed atomically
typedef struct {
	int type;
	unsigned int state;	// 0 free, 1 held, 2 held and someone may wait
	pthread_t owner;	// recursive and error-checking: who holds it
	unsigned int count;	// recursive: how often
} pthread_mutex_t;

typedef struct {
	int type;
} pthread_mutexattr_t;

typedef struct {
	clockid_t clock;
	unsigned int sequence;	// changed by every signal and broadcast
} pthread_cond_t;

typedef struct {
	clockid_t clock;
} pthread_condattr_t;

typedef struct {
	unsigned int state;	// readers, or WRITER (the top bit)
	pthread_t writer;
} pthread_rwlock_t;

typedef struct {
	int unused;
} pthread_rwlockattr_t;

typedef struct {
	unsigned int state;	// 0 not run, 1 running, 2 done
} pthread_once_t;

typedef unsigned int pthread_key_t;

typedef struct {
	unsigned int count;
	unsigned int arrived;
	unsigned int generation;	// changes as the last one arrives
} pthread_barrier_t;

typedef struct {
	int unused;
} pthread_barrierattr_t;

#define PTHREAD_CREATE_JOINABLE 0
#define PTHREAD_CREATE_DETACHED 1

#define PTHREAD_MUTEX_NORMAL 0
#define PTHREAD_MUTEX_RECURSIVE 1
#define PTHREAD_MUTEX_ERRORCHECK 2
#define PTHREAD_MUTEX_DEFAULT PTHREAD_MUTEX_NORMAL

#define PTHREAD_MUTEX_INITIALIZER { PTHREAD_MUTEX_DEFAULT, 0, 0, 0 }
#define PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP { PTHREAD_MUTEX_RECURSIVE, 0, 0, 0 }
#define PTHREAD_COND_INITIALIZER { CLOCK_REALTIME, 0 }
#define PTHREAD_RWLOCK_INITIALIZER { 0, 0 }
#define PTHREAD_ONCE_INIT { 0 }

#define PTHREAD_KEYS_MAX 64
#define PTHREAD_BARRIER_SERIAL_THREAD (-1)
#define PTHREAD_STACK_MIN 16384
#define PTHREAD_DESTRUCTOR_ITERATIONS 4

// Where a thread runs (QOS, pthread_attr_setplacement_np; qos/modules/threads.h)
#define PTHREAD_WORK_LIGHT 0		// mostly waits: a shared core is enough (the default)
#define PTHREAD_WORK_HEAVY 1		// computes: a core of its own; for short-lived work, with WAIT
#define PTHREAD_SHARED_MEMORY_RARELY 0	// another core (the default)
#define PTHREAD_SHARED_MEMORY_OFTEN 1	// near the creating thread
#define PTHREAD_IF_UNMET_START_ANYWAY 0	// wherever there's room (the default)
#define PTHREAD_IF_UNMET_WAIT 1
#define PTHREAD_IF_UNMET_FAIL 2

int pthread_create(pthread_t *thread, const pthread_attr_t *attributes, void *(*start)(void *), void *argument);
int pthread_join(pthread_t thread, void **result);
int pthread_detach(pthread_t thread);
pthread_t pthread_self(void);
int pthread_equal(pthread_t a, pthread_t b);
void pthread_exit(void *result) __attribute__((__noreturn__));

int pthread_attr_init(pthread_attr_t *attributes);
int pthread_attr_destroy(pthread_attr_t *attributes);
int pthread_attr_setdetachstate(pthread_attr_t *attributes, int state);
int pthread_attr_getdetachstate(const pthread_attr_t *attributes, int *state);
int pthread_attr_setstacksize(pthread_attr_t *attributes, size_t size);
int pthread_attr_getstacksize(const pthread_attr_t *attributes, size_t *size);

int pthread_mutexattr_init(pthread_mutexattr_t *attributes);
int pthread_mutexattr_destroy(pthread_mutexattr_t *attributes);
int pthread_mutexattr_settype(pthread_mutexattr_t *attributes, int type);
int pthread_mutexattr_gettype(const pthread_mutexattr_t *attributes, int *type);

int pthread_mutex_init(pthread_mutex_t *mutex, const pthread_mutexattr_t *attributes);
int pthread_mutex_destroy(pthread_mutex_t *mutex);
int pthread_mutex_lock(pthread_mutex_t *mutex);
int pthread_mutex_trylock(pthread_mutex_t *mutex);
int pthread_mutex_timedlock(pthread_mutex_t *__restrict mutex, const struct timespec *__restrict deadline);
int pthread_mutex_unlock(pthread_mutex_t *mutex);

int pthread_condattr_init(pthread_condattr_t *attributes);
int pthread_condattr_destroy(pthread_condattr_t *attributes);
int pthread_condattr_setclock(pthread_condattr_t *attributes, clockid_t clock);

int pthread_cond_init(pthread_cond_t *condition, const pthread_condattr_t *attributes);
int pthread_cond_destroy(pthread_cond_t *condition);
int pthread_cond_wait(pthread_cond_t *__restrict condition, pthread_mutex_t *__restrict mutex);
int pthread_cond_timedwait(pthread_cond_t *__restrict condition, pthread_mutex_t *__restrict mutex,
	const struct timespec *__restrict deadline);
int pthread_cond_signal(pthread_cond_t *condition);
int pthread_cond_broadcast(pthread_cond_t *condition);

int pthread_rwlock_init(pthread_rwlock_t *__restrict lock, const pthread_rwlockattr_t *__restrict attributes);
int pthread_rwlock_destroy(pthread_rwlock_t *lock);
int pthread_rwlock_rdlock(pthread_rwlock_t *lock);
int pthread_rwlock_tryrdlock(pthread_rwlock_t *lock);
int pthread_rwlock_wrlock(pthread_rwlock_t *lock);
int pthread_rwlock_trywrlock(pthread_rwlock_t *lock);
int pthread_rwlock_unlock(pthread_rwlock_t *lock);

int pthread_once(pthread_once_t *once, void (*function)(void));

int pthread_key_create(pthread_key_t *key, void (*destructor)(void *));
int pthread_key_delete(pthread_key_t key);
void *pthread_getspecific(pthread_key_t key);
int pthread_setspecific(pthread_key_t key, const void *value);

int pthread_barrier_init(pthread_barrier_t *__restrict barrier, const pthread_barrierattr_t *__restrict attributes,
	unsigned int count);
int pthread_barrier_destroy(pthread_barrier_t *barrier);
int pthread_barrier_wait(pthread_barrier_t *barrier);

// QOS: where the thread runs (the kernel places it from these answers)
int pthread_attr_setplacement_np(pthread_attr_t *attributes, unsigned int work, unsigned int shared_memory,
	unsigned int if_unmet);
int pthread_attr_getplacement_np(const pthread_attr_t *attributes, unsigned int *work, unsigned int *shared_memory,
	unsigned int *if_unmet);

// BSD: whether the calling thread is the program's first
int pthread_main_np(void);

// Scheduling: one policy (SCHED_OTHER), one priority (0); a thread's name
// (Linux's _np calls) is kept
int pthread_getschedparam(pthread_t thread, int *__restrict policy, struct sched_param *__restrict parameters);
int pthread_setschedparam(pthread_t thread, int policy, const struct sched_param *parameters);
int pthread_setname_np(pthread_t thread, const char *name);
int pthread_getname_np(pthread_t thread, char *name, size_t size);

// The signal mask: the program's (one for all its threads), as sigprocmask
int pthread_sigmask(int how, const sigset_t *__restrict set, sigset_t *__restrict old);

// No fork: the handlers are never called
int pthread_atfork(void (*prepare)(void), void (*parent)(void), void (*child)(void));

_END_STD_C

#endif
