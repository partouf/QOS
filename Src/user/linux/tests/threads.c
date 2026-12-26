/* Threads, for testing QOS's bin/linux: glibc's pthreads (clone3 with
   CLONE_THREAD, futex), thread-local storage, gettid, a condition variable,
   and a POSIX timer that notifies through a thread (SIGEV_THREAD, as vim's
   regexp timeout: glibc's helper thread waits in rt_sigtimedwait), and
   fork from a program with threads: only the calling thread goes on in
   the copy. Exits
   with 42 if all is well, on Linux as well. Built for Linux
   (tools/make_test_disk.sh): gcc -O1 -static -pthread */
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

enum { THREADS = 4, ROUNDS = 100000 };

/* exit_group from a thread that isn't the first, the first in pthread_join
   and another in a read: the program ends, with its code */
static void *exits(void *argument)
{
	usleep(20000);
	_exit(*(int *)argument);
}

static void *reads(void *argument)
{
	char byte;
	return (void *)(long)read(*(int *)argument, &byte, 1);
}

static int ends_from_thread(void)
{
	int ends[2], code = 9, status = 0;
	if (pipe(ends) != 0) {
		return 0;
	}
	const pid_t copy = fork();
	if (copy == 0) {
		pthread_t reader, ender;
		pthread_create(&reader, NULL, reads, &ends[0]);
		pthread_create(&ender, NULL, exits, &code);
		pthread_join(reader, NULL);
		_exit(1);
	}
	pid_t ended = 0;
	for (int i = 0; i < 300 && ended == 0; ++i) {
		usleep(10000);
		ended = waitpid(copy, &status, WNOHANG);
	}
	if (ended == 0) {
		kill(copy, SIGKILL);
	}
	return ended == copy && WIFEXITED(status) && WEXITSTATUS(status) == code;
}

/* fork from a thread that isn't the first: the copy has only it */
static void *forks(void *argument)
{
	(void)argument;
	const pid_t copy = fork();
	if (copy == 0) {
		_exit(7);
	}
	int status = 0;
	const int ok = copy > 0 && waitpid(copy, &status, 0) == copy && WIFEXITED(status) && WEXITSTATUS(status) == 7;
	return (void *)(long)ok;
}

static volatile int keeps_running = 1;

static void *runs(void *argument)
{
	(void)argument;
	while (keeps_running) {
		const struct timespec moment = {0, 1000 * 1000};
		nanosleep(&moment, NULL);
	}
	return NULL;
}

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

static volatile int usr1_seen = 0;
static void on_usr1(int signal)
{
	(void)signal;
	++usr1_seen;
}

/* reads a byte from the pipe's end it is given, waiting for it */
static void *reads_pipe(void *argument)
{
	char byte = 0;
	return read(*(int *)argument, &byte, 1) == 1 && byte == '*' ? (void *)1 : NULL;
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
	pthread_t forker;
	void *forked = NULL;
	check("fork in a thread: the copy exits with 7", pthread_create(&forker, NULL, forks, NULL) == 0
		&& pthread_join(forker, &forked) == 0 && forked == (void *)1);
	pthread_t runner;
	pthread_create(&runner, NULL, runs, NULL);
	const pid_t copy = fork();
	if (copy == 0) {
		_exit(5);	/* the runner isn't in the copy */
	}
	int status = 0;
	check("fork beside a running thread", copy > 0 && waitpid(copy, &status, 0) == copy && WIFEXITED(status)
		&& WEXITSTATUS(status) == 5);
	keeps_running = 0;
	pthread_join(runner, NULL);
	/* a thread waiting in read on a pipe: the others still make their
	 * calls, the write that wakes it included (Node signals its threads so) */
	int ends[2];
	pthread_t reader;
	void *read_result = NULL;
	const int piped = pipe(ends) == 0 && pthread_create(&reader, NULL, reads_pipe, &ends[0]) == 0;
	const struct timespec moment = {0, 100000000};
	nanosleep(&moment, NULL);	/* the reader is waiting by now */
	const int written = piped && getpid() > 0 && write(ends[1], "*", 1) == 1;
	check("a write while another thread waits in read on the pipe", written && pthread_join(reader, &read_result) == 0
		&& read_result == (void *)1);
	/* signal masks: a blocked signal waits, and comes once unblocked */
	struct sigaction usr1 = {0};
	usr1.sa_handler = on_usr1;
	sigaction(SIGUSR1, &usr1, NULL);
	check("exit_group from a thread ends the program", ends_from_thread());
	sigset_t only_usr1, before;
	sigemptyset(&only_usr1);
	sigaddset(&only_usr1, SIGUSR1);
	sigprocmask(SIG_BLOCK, &only_usr1, &before);
	kill(getpid(), SIGUSR1);
	const int while_blocked = usr1_seen;
	sigset_t now;
	sigprocmask(SIG_BLOCK, NULL, &now);
	sigprocmask(SIG_SETMASK, &before, NULL);
	check("a blocked signal waits, and comes once unblocked", while_blocked == 0 && sigismember(&now, SIGUSR1)
		&& usr1_seen == 1);
	printf("%d failed\n", failed);
	return failed == 0 ? 42 : 1;
}
