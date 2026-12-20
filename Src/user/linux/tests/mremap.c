/* mremap and mincore for bin/linux (Src/user/linux/memory.cpp: remap,
   residence): shrinking in place, moving memory with what is in it, code
   moved as Bun moves its own (MREMAP_DONTUNMAP to a place of the kernel's
   choosing, then MREMAP_FIXED onto a reservation) and called there, and
   mincore of memory there and of the lowest page. Built for the build
   machine and put on the test disk (tools/make_test_disk.sh); exits with
   42 if all is well, on Linux too. */
#define _GNU_SOURCE
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#ifndef MREMAP_DONTUNMAP
#define MREMAP_DONTUNMAP 4
#endif

static int failed;

static void check(const char *what, int ok)
{
	printf("%s %s\n", ok ? "pass" : "FAIL", what);
	failed += !ok;
}

int main(void)
{
	const size_t page = (size_t)sysconf(_SC_PAGESIZE);

	char *memory = mmap(NULL, 3 * page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	check("mmap", memory != MAP_FAILED);
	memset(memory, 'q', 3 * page);
	check("shrunk in place", mremap(memory, 3 * page, page, 0) == memory);
	char *moved = mremap(memory, page, 8 * page, MREMAP_MAYMOVE);
	check("grown, moved", moved != MAP_FAILED);
	check("what was in it moved too", moved != MAP_FAILED && moved[0] == 'q' && moved[page - 1] == 'q');
	check("the rest new", moved != MAP_FAILED && moved[8 * page - 1] == 0);
	unsigned char resident[8] = {0};
	check("mincore: there", mincore(moved, 8 * page, resident) == 0 && resident[0] == 1 && resident[7] == 1);
	check("mincore of the lowest page: ENOMEM (not mapped)", mincore(NULL, page, resident) < 0 && errno == ENOMEM);
	check("no moving without MREMAP_MAYMOVE: EINVAL", mremap(moved, 8 * page, 8 * page, MREMAP_FIXED, memory) == MAP_FAILED
		&& errno == EINVAL);

	/* code: mov eax, 42; ret */
	static const unsigned char code[] = {0xB8, 42, 0, 0, 0, 0xC3};
	/* reserved, then writable, then executable, as a JIT takes its pages */
	unsigned char *text = mmap(NULL, page, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
	check("code's page writable", mprotect(text, page, PROT_READ | PROT_WRITE) == 0);
	memcpy(text, code, sizeof(code));
	check("code made executable", mprotect(text, page, PROT_READ | PROT_EXEC) == 0);
	void *reservation = mmap(NULL, 4 * page, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
	check("a reservation", reservation != MAP_FAILED);
	void *aside = mremap(text, page, page, MREMAP_MAYMOVE | MREMAP_DONTUNMAP);
	check("moved aside, the old left (MREMAP_DONTUNMAP)", aside != MAP_FAILED && aside != (void *)text);
	void *placed = mremap(aside, page, page, MREMAP_MAYMOVE | MREMAP_FIXED, reservation);
	check("moved onto the reservation (MREMAP_FIXED)", placed == reservation);
	int (*function)(void) = (int (*)(void))placed;
	check("called there", placed == reservation && function() == 42);

	printf("%d failed\n", failed);
	return failed ? 1 : 42;
}
