/* duptest: dup, dup2 and fcntl(F_DUPFD): several descriptors for one open
   file, with one position, until the last is closed. Plain C: built as a
   QOS program (libposix's descriptor table) and for Linux
   (tools/make_test_disk.sh), to run there and with bin/linux; the results
   must be the same. FILE is made and removed again (default
   data/duptest.txt). Prints with write, not printf: on QOS printf doesn't
   go through descriptor 1. Exits with 42 if all is well. */
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int report = 1;	/* where the results go */
static int failed;

static void check(const char *what, int ok)
{
	write(report, ok ? "pass " : "FAIL ", 5);
	write(report, what, strlen(what));
	write(report, "\n", 1);
	failed += !ok;
}

static int is_closed(int fd)
{
	struct stat status;
	errno = 0;
	return fstat(fd, &status) == -1 && errno == EBADF;
}

static int holds(const char *path, const char *text)
{
	char buffer[200];
	const int fd = open(path, O_RDONLY);
	const long length = read(fd, buffer, sizeof(buffer));
	close(fd);
	return length == (long)strlen(text) && memcmp(buffer, text, length) == 0;
}

int main(int argc, char **argv)
{
	const char *path = argc > 1 ? argv[1] : "data/duptest.txt";
	char text[8];
	int pipe_ends[2];

	int file = open(path, O_RDWR | O_CREAT | O_TRUNC, 0600);
	check("a file to try it with", file > 2);
	int copy = dup(file);
	check("dup: the lowest free number", copy == file + 1);
	check("one position: both write on", write(file, "one ", 4) == 4 && write(copy, "two ", 4) == 4 && write(file, "three", 5) == 5
		&& lseek(copy, 0, SEEK_CUR) == 13);
	check("seeking one moves the other", lseek(file, 4, SEEK_SET) == 4 && read(copy, text, 3) == 3 && memcmp(text, "two", 3) == 0);
	check("closed, the other goes on", close(file) == 0 && is_closed(file) && lseek(copy, 0, SEEK_SET) == 0
		&& read(copy, text, 3) == 3 && memcmp(text, "one", 3) == 0);
	check("the number is free again", dup(copy) == file);
	check("what they wrote", holds(path, "one two three"));

	check("dup2 to a number not in use", dup2(copy, 20) == 20 && lseek(20, 0, SEEK_CUR) == 3);
	check("dup2 onto itself", dup2(20, 20) == 20 && !is_closed(20));
	check("F_DUPFD: from a number on", fcntl(copy, F_DUPFD, 10) == 10 && fcntl(copy, F_DUPFD, 20) == 21);
	errno = 0;
	check("of a closed one: EBADF", dup(25) == -1 && errno == EBADF && dup2(25, 10) == -1 && errno == EBADF && !is_closed(10));
	errno = 0;
	check("to an impossible number: EBADF", dup2(copy, -1) == -1 && errno == EBADF);
	const int other = open(path, O_RDONLY);
	check("opened again: a position of its own", lseek(other, 0, SEEK_CUR) == 0 && lseek(copy, 0, SEEK_CUR) == 3);
	check("dup2 over an open one closes that", dup2(copy, other) == other && lseek(other, 0, SEEK_CUR) == 3);
	close(other);
	close(10);
	close(20);
	close(21);
	close(file);

	/* as a shell does "command >file 2>&1" and afterwards puts all back */
	report = dup(1);
	const int saved_errors = dup(2);
	check("the output kept as another number", report > 2 && saved_errors > 2);
	lseek(copy, 0, SEEK_SET);
	ftruncate(copy, 0);
	const int led = dup2(copy, 1) == 1 && dup2(1, 2) == 2;
	write(1, "to the output\n", 14);
	write(2, "to the errors\n", 14);
	write(1, "again\n", 6);
	const int back = dup2(report, 1) == 1 && dup2(saved_errors, 2) == 2;
	check("1 and 2 led to the file, and back", led && back);
	check("in order, nothing overwritten", holds(path, "to the output\nto the errors\nagain\n"));
	close(saved_errors);

	/* the old way: the lowest free number is the one just closed */
	close(0);
	check("after close(0) a file is 0", open(path, O_RDONLY) == 0 && read(0, text, 6) == 6 && memcmp(text, "to the", 6) == 0);
	close(0);

	check("a pipe", pipe(pipe_ends) == 0);
	const int writer = dup(pipe_ends[1]);
	close(pipe_ends[1]);
	check("written by a copy of its end", write(writer, "hello", 5) == 5 && read(pipe_ends[0], text, 8) == 5);
	close(writer);
	check("its end once the last copy is closed", read(pipe_ends[0], text, 8) == 0);
	close(pipe_ends[0]);

	close(copy);
	unlink(path);
	int made = 0;
	for (int fd; (fd = dup(1)) != -1 && made < 5000; ++made)
		if (fd > 1000)
			break;
	check("many copies, then EMFILE or enough", made > 20);
	for (int fd = 3; fd < 1100; ++fd)
		if (fd != report)
			close(fd);
	check("all closed, one more works", dup(1) == 0 || !is_closed(3));
	write(1, failed ? "FAILED\n" : "0 failed\n", failed ? 7 : 9);
	return failed ? 1 : 42;
}
