/* spawntest: posix_spawn. Plain C: built as a QOS program (libposix) and for
   Linux (gcc, by hand), where the results must be the same but
   for what is marked QOS. Start it with its whole path: it starts itself
   (argv[0]) with a word that says what to do. Exits with the number of checks that failed.
     code N      exits with N
     write N     writes N numbered bytes to its standard output
     count       reads to the end, prints how many bytes, 1 if one is wrong
     copy        its input to its output
     say TEXT.. prints each argument in brackets
     error TEXT  prints it to its standard error
     where       prints $SPAWNTEST, $HOME and the working directory, then
                 changes both
     endless     writes for good */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#ifdef __linux__
#define FILE_PATH "/tmp/spawntest.txt"
#define OTHER_DIRECTORY "/usr"
#else
#define FILE_PATH "/data/test/spawn.txt"
#define OTHER_DIRECTORY "/etc"
#endif

extern char **environ;
static const char *self;
static int failed;

static void check(const char *what, int ok)
{
	printf("%s %s\n", ok ? "pass" : "FAIL", what);
	fflush(stdout);
	failed += !ok;
}

static char byte_at(unsigned at) { return (char)(at * 7 + at / 251); }

static int child(int argc, char **argv)
{
	const char *what = argv[1];
	static char buffer[5000];
	long got;
	if (strcmp(what, "code") == 0) {
		return atoi(argv[2]);
	}
	if (strcmp(what, "write") == 0) {
		const unsigned total = (unsigned)atoi(argv[2]);
		for (unsigned at = 0; at < total;) {
			unsigned count = 0;
			for (; count < sizeof(buffer) && at < total; ++count, ++at) {
				buffer[count] = byte_at(at);
			}
			if (write(1, buffer, count) != (long)count) {
				return 1;
			}
		}
		return 0;
	}
	if (strcmp(what, "count") == 0) {
		unsigned at = 0;
		int wrong = 0;
		while ((got = read(0, buffer, sizeof(buffer))) > 0) {
			for (long i = 0; i < got; ++i, ++at) {
				wrong |= buffer[i] != byte_at(at);
			}
		}
		printf("%u\n", at);
		return wrong;
	}
	if (strcmp(what, "copy") == 0) {
		while ((got = read(0, buffer, sizeof(buffer))) > 0) {
			if (write(1, buffer, (size_t)got) != got) {
				return 1;
			}
		}
		return 0;
	}
	if (strcmp(what, "say") == 0) {
		for (int i = 2; i < argc; ++i) {
			printf("[%s]", argv[i]);
		}
		return 0;
	}
	if (strcmp(what, "error") == 0) {
		fprintf(stderr, "%s", argv[2]);
		return 0;
	}
	if (strcmp(what, "where") == 0) {
		char directory[200];
		const char *value = getenv("SPAWNTEST");
		const char *home = getenv("HOME");
		printf("%s %s %s", value ? value : "-", home ? home : "-", getcwd(directory, sizeof(directory)));
		setenv("SPAWNTEST", "changed", 1);
		return chdir(OTHER_DIRECTORY);
	}
	if (strcmp(what, "endless") == 0) {
		for (;;) {
			if (write(1, buffer, sizeof(buffer)) < 0) {
				return 5;
			}
		}
	}
	return 99;
}

/* Started with these words after argv[0]; the error in *error if not NULL */
static pid_t start(const posix_spawn_file_actions_t *actions, char **environment, const char *one, const char *two, int *error)
{
	char *argv[] = {(char *)self, (char *)one, (char *)two, NULL};
	pid_t pid = -1;
	const int result = posix_spawn(&pid, self, actions, NULL, argv, environment);
	if (error != NULL) {
		*error = result;
	}
	return result == 0 ? pid : -1;
}

/* The exit code, 1000 + the signal, -1 if there is nothing to wait for */
static int code_of(pid_t pid)
{
	int status = 0;
	if (pid <= 0 || waitpid(pid, &status, 0) != pid) {
		return -1;
	}
	return WIFEXITED(status) ? WEXITSTATUS(status) : 1000 + WTERMSIG(status);
}

/* All fd gives until its end, as a string */
static const char *all_of(int fd)
{
	static char text[500];
	size_t length = 0;
	long got;
	while (length < sizeof(text) - 1 && (got = read(fd, text + length, sizeof(text) - 1 - length)) > 0) {
		length += (size_t)got;
	}
	text[length] = '\0';
	close(fd);
	return text;
}

static const char *text_of(const char *path)
{
	const int fd = open(path, O_RDONLY);
	return fd < 0 ? "(none)" : all_of(fd);
}

/* Descriptors as they were when a test is done */
static int is_free(int fd) { return fcntl(fd, F_GETFD) == -1; }

int main(int argc, char **argv)
{
	if (argc > 1) {
		return child(argc, argv);
	}
#ifdef __linux__
	self = argv[0];
#else
	self = "/data/test/spawntest";	/* argv[0] has no '/' in front there */
#endif
	posix_spawn_file_actions_t actions;
	int error;
	int in[2], out[2];
	pid_t pid;

	check("exit code", code_of(start(NULL, environ, "code", "7", NULL)) == 7);
	check("waited for once", waitpid(-1, NULL, 0) == -1 && errno == ECHILD);
	{
		char *nothing[] = {"x", NULL};
		check("no such file", posix_spawn(&pid, "/bin/nothing", NULL, NULL, nothing, environ) == ENOENT);
		check("not executable", posix_spawn(&pid, "/etc/passwd", NULL, NULL, nothing, environ) == EACCES);
		check("not in PATH", posix_spawnp(&pid, "nothing", NULL, NULL, nothing, environ) == ENOENT);
		char *list[] = {"ls", "/etc", NULL};
		posix_spawn_file_actions_init(&actions);
		posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
		check("from PATH, output to /dev/null", posix_spawnp(&pid, "ls", &actions, NULL, list, environ) == 0 && code_of(pid) == 0);
		posix_spawn_file_actions_destroy(&actions);
	}

	/* its output through a pipe, as popen "r" does */
	pipe(out);
	posix_spawn_file_actions_init(&actions);
	posix_spawn_file_actions_adddup2(&actions, out[1], 1);
	posix_spawn_file_actions_addclose(&actions, out[0]);
	posix_spawn_file_actions_addclose(&actions, out[1]);
	{
		char *words[] = {(char *)self, "say", "one", "", "two words", NULL};
		check("started with a pipe", posix_spawn(&pid, self, &actions, NULL, words, environ) == 0);
	}
	close(out[1]);
	check("arguments", strcmp(all_of(out[0]), "[one][][two words]") == 0);
	check("and it ends", code_of(pid) == 0);
	posix_spawn_file_actions_destroy(&actions);

	/* more than a pipe holds, with poll */
	pipe(out);
	posix_spawn_file_actions_init(&actions);
	posix_spawn_file_actions_adddup2(&actions, out[1], 1);
	pid = start(&actions, environ, "write", "300000", NULL);
	close(out[1]);
	fcntl(out[0], F_SETFL, O_NONBLOCK);
	{
		static char buffer[3000];
		unsigned at = 0;
		int wrong = 0;
		long got = 1;
		while (got > 0) {
			struct pollfd waiting = {out[0], POLLIN, 0};
			if (poll(&waiting, 1, 3000) != 1) {
				break;
			}
			got = read(out[0], buffer, sizeof(buffer));
			for (long i = 0; i < got; ++i, ++at) {
				wrong |= buffer[i] != byte_at(at);
			}
		}
		check("300000 bytes", at == 300000 && !wrong && got == 0);
	}
	close(out[0]);
	check("its writer is done", code_of(pid) == 0);
	posix_spawn_file_actions_destroy(&actions);

	/* both ways */
	pipe(in);
	pipe(out);
	posix_spawn_file_actions_init(&actions);
	posix_spawn_file_actions_adddup2(&actions, in[0], 0);
	posix_spawn_file_actions_adddup2(&actions, out[1], 1);
	posix_spawn_file_actions_addclose(&actions, in[0]);
	posix_spawn_file_actions_addclose(&actions, in[1]);
	posix_spawn_file_actions_addclose(&actions, out[0]);
	posix_spawn_file_actions_addclose(&actions, out[1]);
	check("written before it starts", write(in[1], "early ", 6) == 6);
	pid = start(&actions, environ, "copy", NULL, NULL);
	close(in[0]);
	close(out[1]);
	{
		char answer[20] = "";
		size_t length = 0;
		check("written after", write(in[1], "late", 4) == 4);
		while (length < 10) {
			const long got = read(out[0], answer + length, sizeof(answer) - length);
			if (got <= 0) {
				break;
			}
			length += (size_t)got;
		}
		check("back while it runs", length == 10 && memcmp(answer, "early late", 10) == 0);
		struct pollfd waiting = {out[0], POLLIN, 0};
		check("nothing more yet", poll(&waiting, 1, 50) == 0 && waitpid(pid, NULL, WNOHANG) == 0);
		waiting.fd = in[1];
		waiting.events = POLLOUT;
		check("room to write", poll(&waiting, 1, 0) == 1 && waiting.revents == POLLOUT);
		close(in[1]);
		waiting.fd = out[0];
		waiting.events = POLLIN;
		check("it ends once we close", poll(&waiting, 1, 3000) == 1 && read(out[0], answer, 1) == 0 && code_of(pid) == 0);
	}
	close(out[0]);

	/* all written and closed before it starts */
	pipe(in);
	write(in[1], "abc", 3);
	close(in[1]);
	pipe(out);
	posix_spawn_file_actions_destroy(&actions);
	posix_spawn_file_actions_init(&actions);
	posix_spawn_file_actions_adddup2(&actions, in[0], 0);
	posix_spawn_file_actions_adddup2(&actions, out[1], 1);
	pid = start(&actions, environ, "copy", NULL, NULL);
	close(in[0]);
	close(out[1]);
	check("a pipe closed before", strcmp(all_of(out[0]), "abc") == 0 && code_of(pid) == 0);
	posix_spawn_file_actions_destroy(&actions);

	/* "write | count" */
	pipe(in);
	pipe(out);
	posix_spawn_file_actions_init(&actions);
	posix_spawn_file_actions_adddup2(&actions, in[1], 1);
	posix_spawn_file_actions_addclose(&actions, in[0]);
	posix_spawn_file_actions_addclose(&actions, in[1]);
	pid = start(&actions, environ, "write", "200000", NULL);
	posix_spawn_file_actions_destroy(&actions);
	posix_spawn_file_actions_init(&actions);
	posix_spawn_file_actions_adddup2(&actions, in[0], 0);
	posix_spawn_file_actions_adddup2(&actions, out[1], 1);
	posix_spawn_file_actions_addclose(&actions, in[0]);
	posix_spawn_file_actions_addclose(&actions, in[1]);
	{
		const pid_t second = start(&actions, environ, "count", NULL, NULL);
		close(in[0]);
		close(in[1]);
		close(out[1]);
		check("two in a row", strcmp(all_of(out[0]), "200000\n") == 0 && code_of(pid) == 0 && code_of(second) == 0);
	}
	posix_spawn_file_actions_destroy(&actions);

	/* nobody reads any more */
	pipe(out);
	posix_spawn_file_actions_init(&actions);
	posix_spawn_file_actions_adddup2(&actions, out[1], 1);
	posix_spawn_file_actions_addclose(&actions, out[0]);
	posix_spawn_file_actions_addclose(&actions, out[1]);
	pid = start(&actions, environ, "endless", NULL, NULL);
	close(out[1]);
	{
		char byte;
		check("an endless writer", read(out[0], &byte, 1) == 1);
	}
	close(out[0]);
	check("ends by SIGPIPE", code_of(pid) == 1013);
	posix_spawn_file_actions_destroy(&actions);

	/* the errors with the output */
	pipe(out);
	posix_spawn_file_actions_init(&actions);
	posix_spawn_file_actions_adddup2(&actions, out[1], 1);
	posix_spawn_file_actions_adddup2(&actions, 1, 2);
	pid = start(&actions, environ, "error", "oops", NULL);
	close(out[1]);
	check("2>&1 into a pipe", strcmp(all_of(out[0]), "oops") == 0 && code_of(pid) == 0);
	posix_spawn_file_actions_destroy(&actions);

	/* files */
	posix_spawn_file_actions_init(&actions);
	posix_spawn_file_actions_addopen(&actions, 1, FILE_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0644);
#ifndef __linux__
	error = 0;
	posix_spawn_file_actions_t refused;
	posix_spawn_file_actions_init(&refused);
	posix_spawn_file_actions_addopen(&refused, 1, "/tmp/x", O_WRONLY | O_CREAT, 0644);
	start(&refused, environ, "code", "0", &error);
	check("QOS: not into /tmp", error == ENOTSUP);
	posix_spawn_file_actions_destroy(&refused);
	posix_spawn_file_actions_init(&refused);
	posix_spawn_file_actions_adddup2(&refused, 1, 5);
	start(&refused, environ, "code", "0", &error);
	check("QOS: not from 3 on", error == ENOTSUP);
	posix_spawn_file_actions_addclose(&refused, 5);
	check("unless closed again", code_of(start(&refused, environ, "code", "4", NULL)) == 4);
	posix_spawn_file_actions_destroy(&refused);
	check("waiting left nothing", waitpid(-1, NULL, 0) == -1 && errno == ECHILD);
#endif
	{
		char *words[] = {(char *)self, "say", "a", NULL};
		check("into a file", posix_spawn(&pid, self, &actions, NULL, words, environ) == 0 && code_of(pid) == 0
			&& strcmp(text_of(FILE_PATH), "[a]") == 0);
		posix_spawn_file_actions_destroy(&actions);
		posix_spawn_file_actions_init(&actions);
		posix_spawn_file_actions_addopen(&actions, 1, FILE_PATH, O_WRONLY | O_APPEND, 0);
		check("after what is there", posix_spawn(&pid, self, &actions, NULL, words, environ) == 0 && code_of(pid) == 0
			&& strcmp(text_of(FILE_PATH), "[a][a]") == 0);
	}
	posix_spawn_file_actions_destroy(&actions);
	pipe(out);
	posix_spawn_file_actions_init(&actions);
	posix_spawn_file_actions_addopen(&actions, 0, FILE_PATH, O_RDONLY, 0);
	posix_spawn_file_actions_adddup2(&actions, out[1], 1);
	pid = start(&actions, environ, "copy", NULL, NULL);
	close(out[1]);
	check("from a file", strcmp(all_of(out[0]), "[a][a]") == 0 && code_of(pid) == 0);
	posix_spawn_file_actions_destroy(&actions);
	unlink(FILE_PATH);

	pipe(out);
	posix_spawn_file_actions_init(&actions);
	posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
	posix_spawn_file_actions_adddup2(&actions, out[1], 1);
	pid = start(&actions, environ, "copy", NULL, NULL);
	close(out[1]);
	check("from /dev/null", strcmp(all_of(out[0]), "") == 0 && code_of(pid) == 0);
	posix_spawn_file_actions_destroy(&actions);

	posix_spawn_file_actions_init(&actions);
	posix_spawn_file_actions_adddup2(&actions, 20, 1);
	start(&actions, environ, "code", "0", &error);
	check("a closed descriptor", error == EBADF);
	posix_spawn_file_actions_destroy(&actions);

	/* environment and working directory */
	{
		char before[200], after[200], expected[300];
		char *own[] = {"SPAWNTEST=mine", "HOME=/x", NULL};
		const char *value;
		getcwd(before, sizeof(before));
		setenv("SPAWNTEST", "theirs", 1);
		pipe(out);
		posix_spawn_file_actions_init(&actions);
		posix_spawn_file_actions_adddup2(&actions, out[1], 1);
		pid = start(&actions, own, "where", NULL, NULL);
		close(out[1]);
		snprintf(expected, sizeof(expected), "mine /x %s", before);
		check("an environment of its own", strcmp(all_of(out[0]), expected) == 0 && code_of(pid) == 0);
		value = getenv("SPAWNTEST");
		check("what it changes is its own", strcmp(getcwd(after, sizeof(after)), before) == 0 && value && strcmp(value, "theirs") == 0);
		posix_spawn_file_actions_destroy(&actions);

		pipe(out);
		posix_spawn_file_actions_init(&actions);
		posix_spawn_file_actions_adddup2(&actions, out[1], 1);
		posix_spawn_file_actions_addchdir_np(&actions, "/dev/..");
		posix_spawn_file_actions_addchdir_np(&actions, OTHER_DIRECTORY + 1);
		pid = start(&actions, NULL, "where", NULL, NULL);
		close(out[1]);
		check("no environment, another directory", strcmp(all_of(out[0]), "- - " OTHER_DIRECTORY) == 0 && code_of(pid) == 0);
		posix_spawn_file_actions_destroy(&actions);
	}

	/* attributes */
	{
		posix_spawnattr_t attributes;
		sigset_t none;
		short flags = 0;
		char *words[] = {(char *)self, "code", "3", NULL};
		sigemptyset(&none);
		posix_spawnattr_init(&attributes);
		posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETPGROUP);
		posix_spawnattr_setsigmask(&attributes, &none);
		posix_spawnattr_getflags(&attributes, &flags);
		check("attributes", flags == (POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETPGROUP)
			&& posix_spawn(&pid, self, NULL, &attributes, words, environ) == 0 && code_of(pid) == 3);
		posix_spawnattr_destroy(&attributes);
	}

	/* many, so nothing is kept: streams, groups, descriptors */
	{
		int right = 0;
		for (int i = 0; i < 20; ++i) {
			pipe(out);
			posix_spawn_file_actions_init(&actions);
			posix_spawn_file_actions_adddup2(&actions, out[1], 1);
			pid = start(&actions, environ, "write", "10", NULL);
			close(out[1]);
			right += strlen(all_of(out[0])) <= 10 && code_of(pid) == 0;
			posix_spawn_file_actions_destroy(&actions);
		}
		check("twenty times", right == 20);
		check("no descriptor left", is_free(3));
	}
	printf("spawntest: %d failed\n", failed);
	return failed;
}
