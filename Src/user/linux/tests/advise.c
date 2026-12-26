/* madvise(MADV_DONTNEED) for bin/linux (Src/user/linux/memory.cpp:
   advise): private anonymous memory reads as zero afterwards (Go reuses it
   without clearing it), and only that: the pages beside it, a file's and
   shared memory keep what is in them. Without threads, then with one. Put
   on the test disk (tools/make_test_disk.sh); exits with 42 if all is
   well, on Linux too. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#define PAGE ((size_t)4096)
#define PAGES 16

static int failed;
static volatile int may_end;

static void check(const char *what, int ok)
{
	printf("%s %s\n", ok ? "pass" : "FAIL", what);
	failed += !ok;
}

static void *idle(void *argument)
{
	while (!may_end) {
		usleep(1000);
	}
	return argument;
}

static int is_filled(const char *from, size_t length, char with)
{
	for (size_t i = 0; i < length; ++i) {
		if (from[i] != with) {
			return 0;
		}
	}
	return 1;
}

/* The middle of PAGES pages given back */
static void try(const char *what, char *memory)
{
	char *middle = memory + 4 * PAGE;
	memset(memory, 'x', PAGES * PAGE);
	const int result = madvise(middle, 8 * PAGE, MADV_DONTNEED);
	const int is_zero = is_filled(middle, 8 * PAGE, 0);
	const int is_kept = is_filled(memory, 4 * PAGE, 'x') && is_filled(middle + 8 * PAGE, 4 * PAGE, 'x');
	printf("%s\n", what);
	check("  zeroed", result == 0 && is_zero);
	check("  the pages beside it kept", is_kept);
	memset(memory, 'y', PAGES * PAGE);
	check("  written again", is_filled(memory, PAGES * PAGE, 'y'));
}

static void try_all(const char *path)
{
	const int private = MAP_PRIVATE | MAP_ANONYMOUS;
	try("anywhere", mmap(NULL, PAGES * PAGE, PROT_READ | PROT_WRITE, private, -1, 0));
	try("low", mmap((void *)0x20000000, PAGES * PAGE, PROT_READ | PROT_WRITE, private | MAP_FIXED, -1, 0));
	char *reserved = mmap(NULL, 64 * PAGE, PROT_NONE, private, -1, 0);
	try("in a reservation", mmap(reserved, PAGES * PAGE, PROT_READ | PROT_WRITE, private | MAP_FIXED, -1, 0));
	check("reserved, nothing there", madvise(reserved, 64 * PAGE, MADV_DONTNEED) == 0);

	const int file = open(path, O_RDONLY);
	char first[4];
	char *mapped = mmap(NULL, PAGE, PROT_READ | PROT_WRITE, MAP_PRIVATE, file, 0);
	check("a file's: still the file", read(file, first, 4) == 4 && madvise(mapped, PAGE, MADV_DONTNEED) == 0
		&& memcmp(mapped, first, 4) == 0);
	close(file);
	char *shared = mmap(NULL, PAGE, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	memset(shared, 's', PAGE);
	check("shared memory kept", madvise(shared, PAGE, MADV_DONTNEED) == 0 && is_filled(shared, PAGE, 's'));
	/* the file's place taken by anonymous memory */
	mmap(mapped, PAGE, PROT_READ | PROT_WRITE, private | MAP_FIXED, -1, 0);
	memset(mapped, 'z', PAGE);
	check("where a file was: zeroed", madvise(mapped, PAGE, MADV_DONTNEED) == 0 && is_filled(mapped, PAGE, 0));
	check("not a page's address: EINVAL", madvise(mapped + 1, PAGE, MADV_DONTNEED) < 0 && errno == EINVAL);
}

int main(int argc, char **argv)
{
	(void)argc;
	setvbuf(stdout, NULL, _IOLBF, 0);
	try_all(argv[0]);
	char *fixed = mmap(NULL, PAGE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	memset(fixed, 'r', PAGE);
	mprotect(fixed, PAGE, PROT_READ);
	check("read only: zeroed", madvise(fixed, PAGE, MADV_DONTNEED) == 0 && is_filled(fixed, PAGE, 0));
	pthread_t thread;
	pthread_create(&thread, NULL, idle, NULL);
	printf("with a thread\n");
	try_all(argv[0]);
	may_end = 1;
	pthread_join(thread, NULL);
	printf("advise: %d failed\n", failed);
	return failed == 0 ? 42 : 1;
}
