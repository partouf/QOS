/* execve, for testing QOS's bin/linux: the program replaces itself several
   times and checks what stays (its number, open files with their positions,
   the working directory, what it is given) and what doesn't (memory, files
   marked close-on-exec, its environment). Built for Linux
   (tools/make_test_disk.sh); exits with 42 if all is well, there too. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#define TURNS 30
#define SCRIPT "/tmp/linux_exec.script"

static int failed;
static int changed = 1;
static char big[200000];	/* .bss: must be 0 again */
static __thread int own = 7;

static void check(const char *what, int ok)
{
	printf("%s %s\n", ok ? "pass" : "FAIL", what);
	fflush(stdout);
	failed += !ok;
}

static int fails(const char *path, int error, int or_error)
{
	char *arguments[] = {(char *)path, NULL};
	errno = 0;
	return execv(path, arguments) == -1 && (errno == error || errno == or_error);
}

int main(int argc, char **argv)
{
	static char self[300], text[8], numbers[4][16];
	const ssize_t length = readlink("/proc/self/exe", self, sizeof(self) - 1);
	self[length > 0 ? length : 0] = '\0';
	const char *stage = argc > 1 ? argv[1] : "first";

	if (strcmp(stage, "first") == 0) {
		/* what can't be run leaves this program as it is */
		check("no such file: ENOENT", fails("/etc/nosuch", ENOENT, ENOENT));
		check("a directory: EACCES", fails("/etc", EACCES, EACCES));
		check("a text: EACCES or ENOEXEC", fails("/etc/hosts", EACCES, ENOEXEC));
		check("it goes on as it was", changed == 1 && own == 7);

		const int kept = open("/etc/hosts", O_RDONLY);
		const int marked = open("/etc/hosts", O_RDONLY | O_CLOEXEC);
		const int marked_later = open("/etc/hosts", O_RDONLY);
		check("FD_CLOEXEC", fcntl(marked, F_GETFD) == FD_CLOEXEC && fcntl(kept, F_GETFD) == 0
			&& fcntl(marked_later, F_SETFD, FD_CLOEXEC) == 0 && fcntl(marked_later, F_GETFD) == FD_CLOEXEC);
		const int copy = dup(marked);	/* a copy doesn't have the mark */
		check("a copy without it", fcntl(copy, F_GETFD) == 0);
		lseek(kept, 5, SEEK_SET);
		check("chdir", chdir("/etc") == 0);
		changed = 2;
		own = 8;
		memset(big, 'x', sizeof(big));
		memset(malloc(2000000), 'y', 2000000);
		sprintf(numbers[0], "%d", kept);
		sprintf(numbers[1], "%d", marked);
		sprintf(numbers[2], "%d", marked_later);
		sprintf(numbers[3], "%d", copy);
		char id[16];
		sprintf(id, "ID=%d", getpid());
		char *arguments[] = {"another name", "second", numbers[0], numbers[1], numbers[2], numbers[3], "", "a b", NULL};
		char *environment[] = {"ONLY=this", id, NULL};
		printf("going on%s", "\n");
		fflush(stdout);
		execve(self, arguments, environment);
		check("execve", 0);
		return 1;
	}
	if (strcmp(stage, "second") == 0) {
		check("the arguments", argc == 8 && strcmp(argv[0], "another name") == 0 && argv[6][0] == '\0' && strcmp(argv[7], "a b") == 0);
		check("the environment, only that", getenv("ONLY") && strcmp(getenv("ONLY"), "this") == 0 && !getenv("PATH"));
		check("the same number", getenv("ID") && atoi(getenv("ID")) == getpid());
		check("its data as in the file again", changed == 1 && own == 7);
		int zeros = 1;
		for (size_t i = 0; i < sizeof(big); ++i)
			zeros &= big[i] == 0;
		check("its .bss is 0 again", zeros);
		check("the working directory stays", getcwd(text, sizeof(text)) && strcmp(text, "/etc") == 0);
		check("an open file stays, with its position", lseek(atoi(argv[2]), 0, SEEK_CUR) == 5);
		check("marked ones are closed", fcntl(atoi(argv[3]), F_GETFD) == -1 && fcntl(atoi(argv[4]), F_GETFD) == -1);
		check("the copy isn't", fcntl(atoi(argv[5]), F_GETFD) == 0);
		if (failed)
			return 1;
		char count[16], used[32];
		sprintf(count, "%d", TURNS);
		sprintf(used, "%p", malloc(100));
		char *arguments[] = {"x", "turn", count, used, NULL};
		execv(self, arguments);
		return 1;
	}
	if (strcmp(stage, "turn") == 0) {
		/* many times, each with a lot of memory: nothing may pile up */
		const int left = atoi(argv[2]);
		char *memory = mmap(NULL, 20000000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		if (memory == MAP_FAILED) {
			check("memory in every turn", 0);
			return 1;
		}
		for (int i = 0; i < 20000000; i += 4096)
			if (memory[i] != 0)
				return 1;
			else
				memory[i] = 1;
		if (left > 0) {
			char count[16];
			sprintf(count, "%d", left - 1);
			char *arguments[] = {"x", "turn", count, argv[3], NULL};
			execv(self, arguments);
			return 1;
		}
		check("30 times, with 20MB each", 1);
		/* a script with this program as its interpreter */
		const int script = open(SCRIPT, O_WRONLY | O_CREAT | O_TRUNC, 0700);
		dprintf(script, "#! %s  by script \nnot read\n", self);
		fchmod(script, 0700);
		close(script);
		char *arguments[] = {"gone", "one", "two", NULL};
		execv(SCRIPT, arguments);
		check("a script", 0);
		return 1;
	}
	if (strcmp(stage, "by script") == 0) {
		check("a script: interpreter, its argument, path, arguments", argc == 5 && strcmp(argv[2], SCRIPT) == 0
			&& strcmp(argv[3], "one") == 0 && strcmp(argv[4], "two") == 0);
		unlink(SCRIPT);
		printf("%d failed\n", failed);
		return failed ? 1 : 42;
	}
	check("a stage it knows", 0);
	return 1;
}
