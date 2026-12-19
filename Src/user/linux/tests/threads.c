/* Threads, for testing QOS's bin/linux: glibc's pthreads (clone3 with
   CLONE_THREAD, futex), thread-local storage, gettid, a condition variable,
   and a POSIX timer that notifies through a thread (SIGEV_THREAD, as vim's
   regexp timeout: glibc's helper thread waits in rt_sigtimedwait). Exits
   with 42 if all is well, on Linux as well. Built for Linux
   (tools/make_test_disk.sh): gcc -O1 -static -pthread */
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

enum { THREADS = 4, ROUNDS = 100000 };

static int failed;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static long counter;
static __thread int own;	/* each thread's */
static pid_t ids[THREADS];

static void check(const char *what, int ok)
{
	printf("%s %s\n", ok ? "pass" : "FAIL", what);
	failed += !ok;
}

static void *count(void *argument)
{
	const int number = (int)(long)argument;
	own = number;
	ids[number] = (pid_t)syscall(SYS_gettid);
	for (int i = 0; i < ROUNDS; ++i) {
		pthread_mutex_lock(&lock);
		++counter;
		pthread_mutex_unlock(&lock);
	}
	return (void *)(long)(own * 10);	/* its own copy is still its own */
}

static pthread_cond_t changed = PTHREAD_COND_INITIALIZER;
static int ready;

static void *signal_ready(void *argument)
{
	(void)argument;
	pthread_mutex_lock(&lock);
	ready = 1;
	pthread_cond_signal(&changed);
	pthread_mutex_unlock(&lock);
	return NULL;
}

static volatile int expired;

static void on_timer(union sigval value)
{
	expired = value.sival_int;
}

int main(void)
{
	own = 99;
	pthread_t threads[THREADS];
	int started = 1;
	for (long i = 0; i < THREADS; ++i) {
		started &= pthread_create(&threads[i], NULL, count, (void *)i) == 0;
	}
	check("pthread_create", started);
	int results = 1;
	for (long i = 0; i < THREADS && started; ++i) {
		void *result = NULL;
		results &= pthread_join(threads[i], &result) == 0 && (long)result == i * 10;
	}
	check("pthread_join, each its own thread-local value", results);
	check("the count under the mutex", counter == (long)THREADS * ROUNDS);
	check("the first thread's thread-local value kept", own == 99);
	int distinct = ids[0] != getpid();
	for (int i = 1; i < THREADS; ++i) {
		distinct &= ids[i] != ids[0] && ids[i] != getpid();
	}
	check("gettid: an id each", distinct);

	pthread_t other;
	pthread_mutex_lock(&lock);
	pthread_create(&other, NULL, signal_ready, NULL);
	while (!ready) {
		pthread_cond_wait(&changed, &lock);
	}
	pthread_mutex_unlock(&lock);
	pthread_join(other, NULL);
	check("pthread_cond_wait: woken by another thread", ready);

	struct sigevent event;
	memset(&event, 0, sizeof(event));
	event.sigev_notify = SIGEV_THREAD;
	event.sigev_notify_function = on_timer;
	event.sigev_value.sival_int = 7;
	timer_t timer;
	const int created = timer_create(CLOCK_MONOTONIC, &event, &timer) == 0;
	check("timer_create with SIGEV_THREAD", created);
	if (created) {
		struct itimerspec when = {{0, 0}, {0, 50 * 1000 * 1000}};	/* 50 ms */
		check("timer_settime", timer_settime(timer, 0, &when, NULL) == 0);
		for (int i = 0; i < 200 && !expired; ++i) {
			const struct timespec moment = {0, 10 * 1000 * 1000};
			nanosleep(&moment, NULL);
		}
		check("the timer's function ran in a thread", expired == 7);
		check("timer_delete", timer_delete(timer) == 0);
	}
	printf("%d failed\n", failed);
	return failed == 0 ? 42 : 1;
}
