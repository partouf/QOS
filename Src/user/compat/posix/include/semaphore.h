// QOS: <semaphore.h> (picolibc has none): unnamed semaphores for a program
// with one thread (libposix, Src/user/compat/posix/threads.cpp): sem_post counts
// up, sem_wait counts down; waiting at 0 would never end, so it is
// EDEADLK, sem_trywait EAGAIN. No named semaphores (sem_open).
#ifndef QOS_SEMAPHORE_H
#define QOS_SEMAPHORE_H

#include <sys/cdefs.h>
#include <time.h>

_BEGIN_STD_C

typedef struct {
	unsigned int value;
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
