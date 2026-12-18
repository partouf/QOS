/* forktest: fork and waitpid. Plain C: built as a QOS program (libposix) and
   for Linux (tools/make_test_disk.sh), to run there and with bin/linux; the
   results must be the same. Prints with write. Exits with 42 if all is
   well. */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define SHARED "/tmp/forktest.txt"

static int failed;
static int data = 1;
static char many[100000];

#ifdef __linux__
static volatile int noted;
static void note(int signal) { noted = signal; }
#endif

static void check(const char *what, int ok)
{
	write(1, ok ? "pass " : "FAIL ", 5);
	write(1, what, strlen(what));
	write(1, "\n", 1);
	failed += !ok;
}

/* Everything from fd until its end, at most size bytes: how many */
static long read_to_end(int fd, char *into, long size)
{
	long total = 0;
	for (;;) {
		const long got = read(fd, into + total, size - total);
		if (got <= 0)
			return got == 0 ? total : -1;
		total += got;
	}
}

/* The exit code of child, -1 if it ended otherwise */
static int code_of(pid_t child)
{
	int status = 0;
	return waitpid(child, &status, 0) == child && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

static int holds(const char *path, const char *text)
{
	char buffer[100];
	const int file = open(path, O_RDONLY);
	const long length = file < 0 ? -1 : read(file, buffer, sizeof(buffer));
	close(file);
	return length == (long)strlen(text) && memcmp(buffer, text, length) == 0;
}

static void write_file(const char *path, const char *text)
{
	const int file = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	write(file, text, strlen(text));
	close(file);
}

int main(void)
{
	const pid_t self = getpid();
	int *heap = malloc(50000 * sizeof(int));
	int on_stack = 2;
	for (int i = 0; i < 50000; ++i)
		heap[i] = i;
	memset(many, 'm', sizeof(many));
	unsetenv("FORKTEST");
	write_file(SHARED, "from the original");

	pid_t child = fork();
	if (child == 0) {
		/* its memory is as the original's was, and then its own */
		int ok = data == 1 && on_stack == 2 && heap[49999] == 49999 && many[99999] == 'm';
		ok = ok && getpid() != self && getppid() == self;
		ok = ok && holds(SHARED, "from the original");
		data = 10;
		on_stack = 20;
		for (int i = 0; i < 50000; ++i)
			heap[i] = -1;
		memset(many, 'c', sizeof(many));
		free(heap);
		heap = malloc(3000000);
		memset(heap, 1, 3000000);
		write_file(SHARED, "from the copy");
		_exit(ok ? 11 : 12);
	}
	check("fork gives a number", child > 0 && child != self);
	check("the copy had all of it, its own number, /tmp", code_of(child) == 11);
	int same = data == 1 && on_stack == 2 && many[99999] == 'm' && getpid() == self;
	for (int i = 0; i < 50000; ++i)
		same &= heap[i] == i;
	check("the original's memory is untouched", same);
	check("what the copy wrote in /tmp is there", holds(SHARED, "from the copy"));
	errno = 0;
	check("waited for once: ECHILD", waitpid(child, NULL, 0) == -1 && errno == ECHILD);

	/* settings of the registers go along */
	volatile double third = 1.0;
	third /= 3.0;
	child = fork();
	if (child == 0)
		_exit(third * 3.0 > 0.99 && third * 3.0 < 1.01 ? 7 : 8);
	check("floating point in the copy", code_of(child) == 7);

	/* two at a time, the second done first */
	int status = 0;
	const pid_t slow = fork();
	if (slow == 0) {
		usleep(300000);
		_exit(1);
	}
	const pid_t quick = fork();
	if (quick == 0)
		_exit(2);
	check("any: the one that is done first", waitpid(-1, &status, 0) == quick && WEXITSTATUS(status) == 2);
	check("WNOHANG: the other still runs", waitpid(slow, &status, WNOHANG) == 0);
	check("then that one", wait(&status) == slow && WEXITSTATUS(status) == 1);
	check("none left: ECHILD", wait(&status) == -1 && errno == ECHILD);

	/* a copy of a copy */
	child = fork();
	if (child == 0) {
		const pid_t middle = getpid();
		const pid_t inner = fork();
		if (inner == 0)
			_exit(getppid() == middle ? 5 : 6);
		_exit(code_of(inner) == 5 ? 3 : 4);
	}
	check("a copy makes a copy", code_of(child) == 3);

	/* one that faults */
	child = fork();
	if (child == 0) {
		*(volatile int *)0 = 1;
		_exit(0);
	}
	check("a fault in it: a signal", waitpid(child, &status, 0) == child && WIFSIGNALED(status) && WTERMSIG(status) == 11);
	check("the original goes on", data == 1);

	/* open files come along */
	const int file = open(SHARED, O_RDONLY);
	char text[8];
	lseek(file, 5, SEEK_SET);
	child = fork();
	if (child == 0)
		_exit(read(file, text, 3) == 3 && memcmp(text, "the", 3) == 0 ? 9 : 10);
	check("an open file, at its position", code_of(child) == 9);
	close(file);
	unlink(SHARED);

#ifdef __linux__
	sigset_t blocked, none;
	sigemptyset(&none);
	sigemptyset(&blocked);
	sigaddset(&blocked, SIGCHLD);
	sigprocmask(SIG_BLOCK, &blocked, NULL);
	signal(SIGCHLD, note);
	child = fork();
	if (child == 0)
		_exit(13);
	check("sigsuspend: until it ended", sigsuspend(&none) == -1 && errno == EINTR && noted == SIGCHLD);
	check("then its code", code_of(child) == 13);
	signal(SIGCHLD, SIG_DFL);
	signal(SIGUSR1, note);
	raise(SIGUSR1);
	check("raise: the handler", noted == SIGUSR1);

	/* a file they all write to, one after the other, as a shell's
	   redirected loop (libposix: each has its own position) */
	const int together = open(SHARED, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	write(together, "a", 1);
	for (int i = 0; i < 3; ++i) {
		child = fork();
		if (child == 0) {
			write(together, "copy", 4);
			_exit(0);
		}
		code_of(child);
	}
	write(together, "b", 1);
	check("written after each other", holds(SHARED, "acopycopycopyb"));
	lseek(together, 1, SEEK_SET);
	write(together, "X", 1);
	check("moved on purpose", holds(SHARED, "aXopycopycopyb"));
	close(together);
	unlink(SHARED);
#endif

	/* pipes: both have the ends, as on Linux */
	int fds[2];
	char got[16];
	check("a pipe", pipe(fds) == 0);
	child = fork();
	if (child == 0) {
		close(fds[0]);
		_exit(write(fds[1], "through", 7) == 7 ? 21 : 22);
	}
	close(fds[1]);
	check("a pipe: what the copy wrote, then the end", read_to_end(fds[0], got, sizeof(got)) == 7
		&& memcmp(got, "through", 7) == 0);
	check("its code", code_of(child) == 21);
	close(fds[0]);

	pipe(fds);
	write(fds[1], "early", 5);
	child = fork();
	if (child == 0) {
		close(fds[1]);
		const long count = read_to_end(fds[0], got, sizeof(got));
		_exit(count == 10 && memcmp(got, "early late", 10) == 0 ? 23 : 24);
	}
	close(fds[0]);
	write(fds[1], " late", 5);
	close(fds[1]);
	check("the other way, with what was in it before", code_of(child) == 23);

	signal(SIGPIPE, SIG_IGN);
	pipe(fds);
	child = fork();
	if (child == 0)
		_exit(25);
	close(fds[0]);
	code_of(child);
	errno = 0;
	check("no reader left: EPIPE", write(fds[1], "x", 1) == -1 && errno == EPIPE);
	close(fds[1]);

	pipe(fds);
	child = fork();
	if (child == 0) {
		close(fds[0]);
		*(volatile int *)0 = 1;
		_exit(0);
	}
	close(fds[1]);
	check("a copy that faults: the end", read(fds[0], got, 1) == 0);
	code_of(child);
	close(fds[0]);

	pipe(fds);
	fcntl(fds[0], F_SETFL, O_NONBLOCK);
	child = fork();
	if (child == 0) {
		close(fds[0]);
		usleep(100000);
		_exit(write(fds[1], "late", 4) == 4 ? 26 : 27);
	}
	close(fds[1]);
	errno = 0;
	check("non-blocking, nothing yet: EAGAIN", read(fds[0], got, 4) == -1 && errno == EAGAIN);
	struct pollfd ready = {fds[0], POLLIN, 0};
	check("poll: until it is there", poll(&ready, 1, 3000) == 1 && (ready.revents & POLLIN) != 0
		&& read(fds[0], got, 4) == 4 && memcmp(got, "late", 4) == 0);
	check("then its code", code_of(child) == 26);
	close(fds[0]);

	int all = 1;
	for (int i = 0; i < 60; ++i) {
		child = fork();
		if (child == 0)
			_exit(i);
		all &= child > 0 && code_of(child) == i;
	}
	check("60 times", all);
	write(1, failed ? "FAILED\n" : "0 failed\n", failed ? 7 : 9);
	return failed ? 1 : 42;
}
