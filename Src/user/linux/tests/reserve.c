/* Reserved address space (mmap PROT_NONE) for bin/linux
   (Src/user/linux/memory.cpp): it belongs to who reserved it, also where
   memory unmapped before lay (with threads bin/linux keeps those pages and
   gives them out again): no other mapping may come inside it. Go's heap
   is made so. Put on the test disk (tools/make_test_disk.sh);
   exits with 42 if all is well, on Linux too. */
#define _GNU_SOURCE
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#define MB ((size_t)1 << 20)
#define RESERVED (64 * MB)
#define SMALL ((size_t)256 << 10)
#define MAPS 24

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

static char *map(void *at, size_t length, int rights, int flags)
{
	return mmap(at, length, rights, MAP_PRIVATE | MAP_ANONYMOUS | flags, -1, 0);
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

/* A reservation (at hint, or anywhere) after memory there was unmapped,
   small maps after it, then the reservation filled */
static void try(const char *what, int with_hint)
{
	char *old = map((void *)0x300000000000, 8 * MB, PROT_READ | PROT_WRITE, 0);
	memset(old, 1, 8 * MB);
	munmap(old, 8 * MB);
	char *reserved = map(with_hint ? old : NULL, RESERVED, PROT_NONE, 0);
	char *small[MAPS];
	int inside = 0;
	int zeroed = 1;
	for (int i = 0; i < MAPS; ++i) {
		small[i] = map(NULL, SMALL, PROT_READ | PROT_WRITE, 0);
		inside += small[i] + SMALL > reserved && small[i] < reserved + RESERVED;
		zeroed = zeroed && is_filled(small[i], SMALL, 0);
		memset(small[i], 2, SMALL);
	}
	printf("%s\n", what);
	check("  no other mapping inside it", reserved != MAP_FAILED && inside == 0);
	check("  the others zeroed", zeroed);
	char *heap = map(reserved, 16 * MB, PROT_READ | PROT_WRITE, MAP_FIXED);
	check("  memory in it, zeroed", heap == reserved && is_filled(heap, 16 * MB, 0));
	memset(heap, 3, 16 * MB);
	int kept = 1;
	for (int i = 0; i < MAPS; ++i) {
		kept = kept && is_filled(small[i], SMALL, 2);
		munmap(small[i], SMALL);
	}
	check("  the others keep what is in them", kept);
	munmap(reserved, RESERVED);
}

int main(void)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	pthread_t thread;
	pthread_create(&thread, NULL, idle, NULL);
	try("reserved anywhere", 0);
	try("reserved at an address asked for", 1);
	try("again, anywhere", 0);
	may_end = 1;
	pthread_join(thread, NULL);
	printf("reserve: %d failed\n", failed);
	return failed == 0 ? 42 : 1;
}
