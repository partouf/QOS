// Programs of the system (on QOS: QOS's own) with sockets as their standard
// streams, as node starts them: bin/linux carries what goes through
// (socket_streams.cpp). Exits with 42.
#define _GNU_SOURCE
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

static int failed;
static void check(const char *what, int is_ok)
{
	printf("%s %s\n", is_ok ? "pass" : "FAIL", what);
	fflush(stdout);
	failed += !is_ok;
}

static pid_t start(char *const argv[], int *in, int *out, int is_error_too)
{
	int i[2], o[2], started[2];
	socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, i);
	socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, o);
	pipe2(started, O_CLOEXEC);
	const pid_t child = fork();
	if (child == 0) {
		dup2(i[1], 0);
		dup2(o[1], 1);
		if (is_error_too) {
			dup2(o[1], 2);
		}
		execv(argv[0], argv);
		_exit(127);
	}
	close(i[1]);
	close(o[1]);
	close(started[1]);
	char none;
	check("the exec is seen, before the program ends", read(started[0], &none, 1) == 0 && waitpid(child, 0, WNOHANG) == 0);
	close(started[0]);
	*in = i[0];
	*out = o[0];
	return child;
}

int main(void)
{
	enum { SIZE = 1000000 };
	char *const sent = malloc(SIZE), *const got = malloc(SIZE + 1);
	int in, out, status;
	for (int i = 0; i < SIZE; ++i) {
		sent[i] = (char)(i * 7 + i / 251);
	}

	pid_t child = start((char *[]){"/bin/cat", 0}, &in, &out, 0);
	int written = 0, count = 0, is_over = 0;
	fcntl(in, F_SETFL, O_NONBLOCK);
	while (!is_over) {
		struct pollfd fds[] = {{out, POLLIN, 0}, {in, POLLOUT, 0}};
		if (poll(fds, written < SIZE ? 2 : 1, 5000) <= 0) {
			break;
		}
		if (written < SIZE && fds[1].revents != 0) {
			const ssize_t n = write(in, sent + written, SIZE - written);
			written += n > 0 ? n : 0;
			if (written == SIZE) {
				close(in);
			}
		}
		if (fds[0].revents != 0) {
			const ssize_t n = read(out, got + count, SIZE + 1 - count);
			is_over = n <= 0;
			count += n > 0 ? n : 0;
		}
	}
	check("cat: 1MB through both sockets, unchanged", is_over && count == SIZE && memcmp(sent, got, SIZE) == 0);
	check("cat: exit code 0", waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0);
	close(out);

	child = start((char *[]){"/bin/sh", "-c", "cat; echo one; cat /nothere; echo two; exit 5", 0}, &in, &out, 1);
	close(in);
	count = 0;
	for (ssize_t n; (n = read(out, got + count, SIZE - count)) > 0; count += n) { }
	got[count] = '\0';
	const char *const one = strstr(got, "one\n"), *const error = strstr(got, "nothere"), *const two = strstr(got, "two\n");
	check("sh: output and errors through one socket, in order", one != 0 && error > one && two > error);
	check("sh: its exit code", waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 5);
	close(out);

	child = start((char *[]){"/bin/cat", 0}, &in, &out, 0);
	close(out);
	write(in, sent, 100);	// cat's output has nobody: it ends, or at its input's end
	close(in);
	check("cat: ends when nobody reads", waitpid(child, &status, 0) == child);

	char *const linked = access("/data", W_OK) == 0 ? "/data/qosexec-link" : "/tmp/qosexec-link";
	unlink(linked);
	check("a link to a program made", symlink("/bin/cat", linked) == 0);
	child = start((char *[]){linked, 0}, &in, &out, 0);
	write(in, "through\n", 8);
	close(in);
	check("the program behind a link runs", read(out, got, SIZE) == 8 && memcmp(got, "through\n", 8) == 0);
	check("its exit code", waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0);
	close(out);
	unlink(linked);

	printf("%d failed\n", failed);
	return failed != 0 ? 1 : 42;
}
