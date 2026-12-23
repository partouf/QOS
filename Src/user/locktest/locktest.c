/* locktest: advisory file locks between two programs (fcntl, flock,
   lockf on fs's lock table): conflicts of shared and exclusive locks,
   ranges apart, a program's own locks merged, split and made exclusive,
   F_GETLK naming the holder, F_SETLKW woken when the other lets go or ends,
   flock on the whole file, close dropping fcntl's locks, the program's own
   events kept while it waits. The second program
   is a copy (fork); they take turns over two pipes. Exits with 0 if all is
   well. locktest [FILE] (default /data/locktest.dat). */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static const char *path = "/data/locktest.dat";

/* SQLite's lock bytes (os_unix.c), far past the end of the file */
#define PENDING_BYTE 0x40000000
#define RESERVED_BYTE (PENDING_BYTE + 1)
#define SHARED_FIRST (PENDING_BYTE + 2)
#define SHARED_SIZE 510
static int failed;
static int to_child[2];

/* subscription.cpp */
int locktest_make_topic(void);
int locktest_publish(unsigned kind);
int locktest_subscribe(void);
int locktest_received(unsigned kind);
#define EVENT_KIND 7
static int to_parent[2];

static void say(const char *format, ...)
{
	char line[200];
	va_list arguments;
	va_start(arguments, format);
	const int length = vsnprintf(line, sizeof(line), format, arguments);
	va_end(arguments);
	write(1, line, length < (int)sizeof(line) ? (size_t)length : sizeof(line) - 1);
}

static void check(const char *what, int ok)
{
	say("%s %s\n", ok ? "pass" : "FAIL", what);
	failed += !ok;
}

static long long now_us(void)
{
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return (long long)now.tv_sec * 1000000 + now.tv_nsec / 1000;
}

/* Turns: a number over a pipe */
static void tell(int fd, long long value) { write(fd, &value, sizeof(value)); }

static long long await(int fd)
{
	long long value = -1;
	read(fd, &value, sizeof(value));
	return value;
}

static int set(int fd, int command, short type, off_t start, off_t length)
{
	struct flock lock;
	memset(&lock, 0, sizeof(lock));
	lock.l_type = type;
	lock.l_whence = SEEK_SET;
	lock.l_start = start;
	lock.l_len = length;
	return fcntl(fd, command, &lock);
}

static struct flock probe(int fd, short type, off_t start, off_t length)
{
	struct flock lock;
	memset(&lock, 0, sizeof(lock));
	lock.l_type = type;
	lock.l_whence = SEEK_SET;
	lock.l_start = start;
	lock.l_len = length;
	if (fcntl(fd, F_GETLK, &lock) != 0)
		lock.l_type = -1;
	return lock;
}

static int is_lock(struct flock lock, short type, off_t start, off_t length, pid_t holder)
{
	return lock.l_type == type && lock.l_start == start && lock.l_len == length && lock.l_pid == (short)holder;
}

/* The copy's part; its checks are printed as the parent's */
static int child(pid_t parent)
{
	const int fd = open(path, O_RDWR);
	if (fd < 0)
		return 10;
	await(to_child[0]); /* parent: exclusive [0,10) */
	check("shared over another's exclusive: EAGAIN", set(fd, F_SETLK, F_RDLCK, 5, 10) != 0 && errno == EAGAIN);
	check("exclusive beside it: granted", set(fd, F_SETLK, F_WRLCK, 10, 10) == 0);
	check("F_GETLK names the holder", is_lock(probe(fd, F_WRLCK, 0, 100), F_WRLCK, 0, 10, parent));
	tell(to_parent[1], 0);

	await(to_child[0]); /* parent: [0,3) [5,10) exclusive, [20,25) shared, [25,26) exclusive, [26,40) shared */
	check("unlocked middle part free", probe(fd, F_WRLCK, 3, 2).l_type == F_UNLCK);
	check("split: left part", is_lock(probe(fd, F_WRLCK, 0, 1), F_WRLCK, 0, 3, parent));
	check("split: right part", is_lock(probe(fd, F_WRLCK, 5, 1), F_WRLCK, 5, 5, parent));
	check("shared beside an exclusive one: only that conflicts", is_lock(probe(fd, F_RDLCK, 20, 20), F_WRLCK, 25, 1, parent));
	check("merged shared, then cut by the exclusive one: left", is_lock(probe(fd, F_WRLCK, 20, 1), F_RDLCK, 20, 5, parent));
	check("merged shared, then cut by the exclusive one: right", is_lock(probe(fd, F_WRLCK, 30, 1), F_RDLCK, 26, 14, parent));
	check("shared with shared: granted", set(fd, F_SETLK, F_RDLCK, 30, 5) == 0);
	check("own lock: F_GETLK ignores it", probe(fd, F_WRLCK, 10, 10).l_type == F_UNLCK);
	set(fd, F_SETLK, F_UNLCK, 0, 0);
	tell(to_parent[1], 0);

	/* waiting: the parent lets go of [0,3) after a while */
	await(to_child[0]);
	const long long before = now_us();
	const int taken = set(fd, F_SETLKW, F_WRLCK, 0, 1);
	const long long after = now_us();
	const long long released = await(to_child[0]);
	check("F_SETLKW: granted once the other let go", taken == 0);
	say("     waited %lld ms, woken %lld us after the release\n", (after - before) / 1000, after - released);
	check("F_SETLKW: woken promptly (under 100 ms after the release)", after - released < 100000 && after - before >= 200000);
	set(fd, F_SETLK, F_UNLCK, 0, 0);

	/* ending: take [50,60) and end without letting go */
	check("exclusive [50,60) for the end", set(fd, F_SETLK, F_WRLCK, 50, 10) == 0);
	tell(to_parent[1], 0);
	struct timespec rest = {0, 300 * 1000000};
	nanosleep(&rest, 0);
	tell(to_parent[1], now_us());
	_exit(failed ? 1 : 0); /* fs drops its locks when it ends */
}

/* A second copy for flock and close: answers what the parent asks */
static int flock_child(void)
{
	const int fd = open(path, O_RDWR);
	if (fd < 0)
		return 10;
	for (;;) {
		const long long question = await(to_child[0]);
		long long answer = 0;
		if (question == 1)
			answer = flock(fd, LOCK_EX | LOCK_NB) != 0 && errno == EWOULDBLOCK;	/* busy? */
		else if (question == 2) {
			answer = flock(fd, LOCK_SH | LOCK_NB) != 0 && errno == EWOULDBLOCK;
			if (!answer)
				flock(fd, LOCK_UN);	/* only asked whether it could */
		}
		else if (question == 3)
			answer = probe(fd, F_WRLCK, 0, 0).l_type == F_UNLCK;	/* free? */
		else if (question == 4 || question == 5) {	/* SQLite's shared range, its pending byte: busy? */
			const off_t start = question == 4 ? SHARED_FIRST : PENDING_BYTE;
			const off_t length = question == 4 ? SHARED_SIZE : 1;
			const short type = question == 4 ? F_RDLCK : F_WRLCK;
			answer = set(fd, F_SETLK, type, start, length) != 0 && (errno == EAGAIN || errno == EACCES);
			if (!answer)
				set(fd, F_SETLK, F_UNLCK, start, length);
		}
		else
			return failed ? 1 : 0;
		tell(to_parent[1], answer);
	}
}

static long long ask(long long question)
{
	tell(to_child[1], question);
	return await(to_parent[0]);
}

int main(int argc, char **argv)
{
	if (argc > 1)
		path = argv[1];
	const int fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0644);
	check("open", fd >= 0);
	char bytes[100];
	memset(bytes, 'l', sizeof(bytes));
	check("write", write(fd, bytes, sizeof(bytes)) == sizeof(bytes));
	check("pipes", pipe(to_child) == 0 && pipe(to_parent) == 0);
	const pid_t self = getpid();

	pid_t pid = fork();
	if (pid == 0)
		_exit(child(self));
	check("exclusive [0,10)", set(fd, F_SETLK, F_WRLCK, 0, 10) == 0);
	tell(to_child[1], 0);
	await(to_parent[0]);
	check("F_GETLK names the copy", is_lock(probe(fd, F_WRLCK, 10, 1), F_WRLCK, 10, 10, pid));
	check("shared [20,30)", set(fd, F_SETLK, F_RDLCK, 20, 10) == 0);
	check("shared [30,40) (merged)", set(fd, F_SETLK, F_RDLCK, 30, 10) == 0);
	check("exclusive [25,26) over own shared", set(fd, F_SETLK, F_WRLCK, 25, 1) == 0);
	check("unlock [3,5): split", set(fd, F_SETLK, F_UNLCK, 3, 2) == 0);
	tell(to_child[1], 0);
	await(to_parent[0]);
	check("exclusive over the copy's former shared: granted", set(fd, F_SETLK, F_WRLCK, 30, 1) == 0);
	set(fd, F_SETLK, F_UNLCK, 20, 0);

	/* waiting: the copy waits for [0,1), let go of after 300 ms */
	tell(to_child[1], 0);
	struct timespec rest = {0, 300 * 1000000};
	nanosleep(&rest, 0);
	check("unlock [0,10)", set(fd, F_SETLK, F_UNLCK, 0, 10) == 0);
	tell(to_child[1], now_us());

	/* ending: the copy ends holding [50,60) */
	await(to_parent[0]);
	check("[50,60) busy while the copy holds it", set(fd, F_SETLK, F_WRLCK, 50, 10) != 0 && errno == EAGAIN);
	const long long before = now_us();
	const int taken = set(fd, F_SETLKW, F_WRLCK, 55, 1);
	const long long after = now_us();
	const long long ended = await(to_parent[0]);
	check("F_SETLKW: granted once the copy ended", taken == 0);
	say("     waited %lld ms, %lld us after the copy's last word\n", (after - before) / 1000, after - ended);
	check("F_SETLKW: woken promptly by the end (under 200 ms)", ended > 0 && after - ended < 200000);
	int status = 0;
	check("the copy", waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);
	set(fd, F_SETLK, F_UNLCK, 0, 0);

	/* flock and close */
	pid = fork();
	if (pid == 0)
		_exit(flock_child());
	check("flock exclusive", flock(fd, LOCK_EX) == 0);
	check("flock: the copy's exclusive is refused", ask(1) == 1);
	check("flock: the copy's shared is refused", ask(2) == 1);
	const int other = open(path, O_RDWR);
	check("flock: another open file of this program is refused", flock(other, LOCK_EX | LOCK_NB) != 0 && errno == EWOULDBLOCK);
	const int copy = dup(fd);
	check("flock: through a dup, the same open file: granted", flock(copy, LOCK_EX | LOCK_NB) == 0);
	close(copy);
	check("flock: held after a dup's close", ask(1) == 1);
	check("flock: shared after exclusive (converted)", flock(fd, LOCK_SH) == 0);
	check("flock: the copy's shared is granted now", ask(2) == 0);
	check("flock: the copy's exclusive still refused", ask(1) == 1);
	check("flock: unlock", flock(fd, LOCK_UN) == 0);

	check("lockf F_TLOCK whole file", lseek(other, 0, SEEK_SET) == 0 && lockf(other, F_TLOCK, 0) == 0);
	check("the copy sees it", ask(3) == 0);
	const int third = open(path, O_RDONLY);
	close(third);
	check("closing another descriptor of the file drops fcntl's locks", ask(3) == 1);
	check("lockf F_TEST: free", lockf(other, F_TEST, 0) == 0);

	/* as SQLite's unix VFS: two connections (descriptors) of one program */
	const int writer = open(path, O_RDWR);
	const int reader = open(path, O_RDONLY);
	check("sqlite: pending, shared range, pending let go",
		set(writer, F_SETLK, F_RDLCK, PENDING_BYTE, 1) == 0 && set(writer, F_SETLK, F_RDLCK, SHARED_FIRST, SHARED_SIZE) == 0
			&& set(writer, F_SETLK, F_UNLCK, PENDING_BYTE, 1) == 0);
	check("sqlite: the copy shares the range", ask(4) == 0);
	check("sqlite: the other connection's shared lock doesn't block", set(reader, F_SETLK, F_RDLCK, SHARED_FIRST, SHARED_SIZE) == 0);
	check("sqlite: reserved, then pending (two calls)",
		set(writer, F_SETLK, F_WRLCK, RESERVED_BYTE, 1) == 0 && set(writer, F_SETLK, F_WRLCK, PENDING_BYTE, 1) == 0);
	check("sqlite: the copy's pending is refused (EAGAIN or EACCES)", ask(5) == 1);
	check("sqlite: own shared range made exclusive", set(writer, F_SETLK, F_WRLCK, SHARED_FIRST, SHARED_SIZE) == 0);
	check("sqlite: the copy's shared refused now", ask(4) == 1);
	check("sqlite: exclusive made shared again", set(writer, F_SETLK, F_RDLCK, SHARED_FIRST, SHARED_SIZE) == 0);
	check("sqlite: the copy shares it again", ask(4) == 0);
	check("sqlite: pending and reserved let go in one call, through the read-only descriptor",
		set(reader, F_SETLK, F_UNLCK, PENDING_BYTE, 2) == 0);
	check("sqlite: the copy's pending granted", ask(5) == 0);
	check("sqlite: F_GETLK F_WRLCK on the read-only descriptor: free", probe(reader, F_WRLCK, PENDING_BYTE, 1).l_type == F_UNLCK);
	check("sqlite: F_WRLCK on the read-only descriptor: EBADF", set(reader, F_SETLK, F_WRLCK, PENDING_BYTE, 1) != 0 && errno == EBADF);
	check("sqlite: let go of all (start 0, length 0)", set(writer, F_SETLK, F_UNLCK, 0, 0) == 0);
	check("sqlite: the copy sees the whole file free", ask(3) == 1);
	close(reader);
	close(writer);
	tell(to_child[1], 0);
	check("the flock copy", waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);

	/* /tmp: a copy shares it */
	const int temporary = open("/tmp/locktest", O_RDWR | O_CREAT, 0644);
	check("/tmp: exclusive", temporary >= 0 && set(temporary, F_SETLK, F_WRLCK, 0, 0) == 0);
	pid = fork();
	if (pid == 0)
		_exit(set(temporary, F_SETLK, F_WRLCK, 0, 1) != 0 && errno == EAGAIN ? 0 : 1);
	check("/tmp: a copy sees the same file's lock", waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);
	/* events of the program's own subscription stay in its mailbox while it waits for a lock */
	pid = fork();
	if (pid == 0) {
		if (!locktest_make_topic() || set(fd, F_SETLK, F_WRLCK, 0, 1) != 0)
			_exit(1);
		tell(to_parent[1], 0);
		await(to_child[0]); /* the original subscribed, about to wait */
		struct timespec pause = {0, 200 * 1000000};
		nanosleep(&pause, 0);
		const int published = locktest_publish(EVENT_KIND);
		nanosleep(&pause, 0);
		set(fd, F_SETLK, F_UNLCK, 0, 0);
		await(to_child[0]); /* kept until the original has looked: the topic goes with it */
		_exit(published ? 0 : 2);
	}
	await(to_parent[0]);
	check("events: subscribed to the copy's topic", locktest_subscribe());
	tell(to_child[1], 0);
	const long long waiting_since = now_us();
	check("events: F_SETLKW granted", set(fd, F_SETLKW, F_WRLCK, 0, 1) == 0);
	say("     waited %lld ms\n", (now_us() - waiting_since) / 1000);
	check("events: the event published meanwhile is still in the mailbox", locktest_received(EVENT_KIND));
	tell(to_child[1], 0);
	check("events: the copy", waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0);
	set(fd, F_SETLK, F_UNLCK, 0, 0);

	check("F_SETLK on a pipe: EINVAL", set(to_child[0], F_SETLK, F_WRLCK, 0, 0) != 0 && errno == EINVAL);

	close(fd);
	close(other);
	close(temporary);
	unlink(path);
	unlink("/tmp/locktest");
	say("%s: %d failed\n", failed ? "FAIL" : "ok", failed);
	return failed ? 1 : 0;
}
