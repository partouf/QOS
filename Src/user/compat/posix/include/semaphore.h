// QOS: <semaphore.h> (picolibc has none): unnamed semaphores between a
// program's threads (libpthread, Src/user/compat/pthread): sem_post
// counts up and wakes a waiter, sem_wait counts down or waits at 0 (in the
// kernel, threads::wait_while), sem_trywait EAGAIN at 0. No named
// semaphores (sem_open), none shared between programs (pshared: ENOSYS).
#ifndef QOS_SEMAPHORE_H
#define QOS_SEMAPHORE_H

#include <sys/cdefs.h>
#include <time.h>

_BEGIN_STD_C

typedef struct {
	unsigned int value;	// waited on (threads::wait_while) when 0
} sem_t;

#define SEM_VALUE_MAX 0x7FFFFFFF

int sem_init(sem_t *semaphore, int shared, unsigned int value);
int sem_destroy(sem_t *semaphore);
int sem_post(sem_t *semaphore);
int sem_wait(sem_t *semaphore);
int sem_trywait(sem_t *semaphore);
int sem_timedwait(sem_t *__restrict semaphore, const struct timespec *__restrict deadline);
int sem_getvalue(sem_t *__restrict semaphore, int *__restrict value);

_END_STD_C

#endif
