/* Memory writable and executable at once (Docs/Signing.md): what a JIT
   compiler does, as V8 does it: a reservation of 512MB made writable and
   executable while threads run, code written and called, on several
   threads at once; "exec FILE": such memory, then execve of FILE refused.
   Put on the test disk three times
   (tools/make_test_disk.sh): signed for it (jit allowed UNSIGNED_PROGRAM...),
   signed without it, and changed after signing (jit refused). Exits with
   42 if all is well; "allowed" also on Linux, but for the last checks. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#define RANGE ((size_t)512 << 20)
#define THREADS 4
#define PLACES 200
#define ALL (PROT_READ | PROT_WRITE | PROT_EXEC)

static int failed;
static unsigned char *range;
static volatile int may_end;

static void check(const char *what, int ok)
{
	printf("%s %s\n", ok ? "pass" : "FAIL", what);
	failed += !ok;
}

/* mov eax, value; ret */
static void write_code(unsigned char *at, uint32_t value)
{
	at[0] = 0xB8;
	memcpy(at + 1, &value, 4);
	at[5] = 0xC3;
}

static uint32_t call(void *at) { return ((uint32_t (*)(void))at)(); }

static void *idle(void *argument)
{
	while (!may_end) {
		usleep(1000);
	}
	return argument;
}

/* Every thread its own 64 bytes of the same new pages: a page must come
   zeroed, and what one thread wrote must stay */
static void *writes(void *argument)
{
	const size_t self = (size_t)argument;
	size_t wrong = 0;
	for (size_t i = 0; i < PLACES; ++i) {
		unsigned char *at = range + i * 4096 * 5 + self * 64;
		for (int j = 0; j < 64; ++j) {
			wrong += at[j] != 0;
		}
		write_code(at, (uint32_t)(i * THREADS + self));
		wrong += call(at) != i * THREADS + self;
	}
	for (size_t i = 0; i < PLACES; ++i) {
		wrong += call(range + i * 4096 * 5 + self * 64) != i * THREADS + self;
	}
	return (void *)wrong;
}

static int refused(void)
{
	void *memory = mmap(NULL, 4096, ALL, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	check("mmap: refused", memory == MAP_FAILED && errno == EACCES);
	range = mmap(NULL, RANGE, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
	check("mprotect of a reservation: refused", mprotect(range, RANGE, ALL) == -1 && errno == EACCES);
	return failed;
}

static int code_of(pid_t child)
{
	int status = 0;
	waitpid(child, &status, 0);
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	if (argc > 1 && strcmp(argv[1], "refused") == 0) {
		return refused() == 0 ? 42 : 1;
	}
	if (argc > 2 && strcmp(argv[1], "exec") == 0) {	/* the next program, not signed for it, gets none */
		range = mmap(NULL, 1 << 20, ALL, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		check("writable and executable before execve", range != MAP_FAILED);
		execl(argv[2], argv[2], "refused", (char *)NULL);
		return 1;
	}
	pthread_t waiting;
	check("a thread", pthread_create(&waiting, NULL, idle, NULL) == 0);
	range = mmap(NULL, RANGE, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
	check("512MB made writable and executable, with a thread", range != MAP_FAILED && mprotect(range, RANGE, ALL) == 0);
	if (failed != 0) {
		return 1;
	}
	check("its last page is there, zeroed", range[RANGE - 1] == 0);
	write_code(range + RANGE - 4096, 7);
	check("code written there runs", call(range + RANGE - 4096) == 7);
	write_code(range + RANGE - 4096, 8);
	check("and again, changed", call(range + RANGE - 4096) == 8);

	pthread_t threads[THREADS];
	size_t wrong = 0;
	for (size_t i = 0; i < THREADS; ++i) {
		pthread_create(&threads[i], NULL, writes, (void *)i);
	}
	for (size_t i = 0; i < THREADS; ++i) {
		void *result;
		pthread_join(threads[i], &result);
		wrong += (size_t)result;
	}
	check("threads writing and running code in the same new pages", wrong == 0);

	unsigned char *memory = mmap(NULL, 8192, ALL, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	check("mmap writable and executable", memory != MAP_FAILED);
	if (memory != MAP_FAILED) {
		write_code(memory + 4096, 9);
		check("code there runs", call(memory + 4096) == 9);
	}
	may_end = 1;
	pthread_join(waiting, NULL);
	if (argc < 3) {
		return failed == 0 ? 42 : 1;
	}

	/* QOS's own rules, from here on */
	const int file = open(argv[2], O_RDONLY);
	check("an unsigned program: no code of it", file >= 0
		&& mmap(NULL, 4096, PROT_READ | PROT_EXEC, MAP_PRIVATE, file, 0) == MAP_FAILED && errno == EACCES);
	check("nor its data", mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE, file, 0) == MAP_FAILED && errno == EACCES);
	const int text = open("/etc/hosts", O_RDONLY);
	check("nor of any other unsigned file", text >= 0
		&& mmap(NULL, 4096, PROT_READ, MAP_PRIVATE, text, 0) == MAP_FAILED && errno == EACCES);
	check("which can be read", read(text, &(char){0}, 1) == 1);
	pid_t child = fork();
	if (child == 0) {
		write_code(range + RANGE - 4096, 10);
		write_code(range + RANGE - 40960, 11);	/* a page not there yet */
		memory = mmap(NULL, 4096, ALL, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		_exit(call(range + RANGE - 4096) == 10 && call(range + RANGE - 40960) == 11 && memory != MAP_FAILED ? 42 : 1);
	}
	check("a copy may do the same", code_of(child) == 42);
	check("and leaves the original's alone", call(range + RANGE - 4096) == 8);
	for (int i = 2; i < argc; ++i) {	/* programs not signed for it */
		child = fork();
		if (child == 0) {
			execl(argv[i], argv[i], "refused", (char *)NULL);
			_exit(1);
		}
		check("a program not signed for it, started by a copy, gets none", code_of(child) == 42);
	}
	check("given back", munmap(range, RANGE) == 0);
	printf("jit: %d failed\n", failed);
	return failed == 0 ? 42 : 1;
}
