/* memfdtest: memfd_create, ftruncate, mmap(MAP_SHARED) of it, shared with a
   copy (fork). Plain C: built as a QOS program (libposix) and for Linux
   (tools/make_test_disk.sh), to run there and with bin/linux; the results
   must be the same. Prints with write. Exits with 42 if all is well. */
#define _GNU_SOURCE
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define PAGE 4096

static int failed;

static void check(const char *what, int ok)
{
	write(1, ok ? "pass " : "FAIL ", 5);
	write(1, what, strlen(what));
	write(1, "\n", 1);
	failed += !ok;
}

static long size_of(int fd)
{
	struct stat status;
	return fstat(fd, &status) == 0 ? (long)status.st_size : -1;
}

int main(void)
{
	const int fd = memfd_create("memfdtest", MFD_CLOEXEC);
	check("memfd_create", fd >= 0);
	check("empty", size_of(fd) == 0);
	const long size = 3 * PAGE + 100;
	check("ftruncate", ftruncate(fd, size) == 0 && size_of(fd) == size);
	char got[8] = {0};
	check("pwrite, pread", pwrite(fd, "hello", 5, 0) == 5 && pread(fd, got, 5, 0) == 5 && memcmp(got, "hello", 5) == 0);

	char *shared = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	check("mmap shared", shared != MAP_FAILED);
	if (shared == MAP_FAILED)
		return 1;
	check("shows what was written", memcmp(shared, "hello", 5) == 0);
	shared[2 * PAGE] = 'x';
	check("a write there reads back", pread(fd, got, 1, 2 * PAGE) == 1 && got[0] == 'x');
	const char *reader = mmap(NULL, size, PROT_READ, MAP_SHARED, fd, 0);
	check("a second, read-only", reader != MAP_FAILED && reader != shared && reader[2 * PAGE] == 'x');
	char *own = mmap(NULL, PAGE, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
	check("a private copy", own != MAP_FAILED && own[0] == 'h');
	if (own != MAP_FAILED)
		own[0] = 'H';
	check("is its own", shared[0] == 'h');

	const long bigger = 64 * PAGE;
	check("grown", ftruncate(fd, bigger) == 0 && size_of(fd) == bigger);
	check("the map before stays", shared[0] == 'h' && shared[2 * PAGE] == 'x');
	char *whole = mmap(NULL, bigger, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	check("a map of all of it", whole != MAP_FAILED && whole[0] == 'h' && whole[60 * PAGE] == 0);
	if (whole != MAP_FAILED)
		whole[60 * PAGE] = 'z';
	check("the new part reads back", pread(fd, got, 1, 60 * PAGE) == 1 && got[0] == 'z');
	whole[1] = 'E';
	check("and the old part is the same", shared[1] == 'E');

	const pid_t child = fork();
	if (child == 0) {
		shared[100] = 'c';
		_exit(shared[0] == 'h' ? 7 : 8);
	}
	int status = 0;
	check("a copy (fork) shares it", child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status)
		&& WEXITSTATUS(status) == 7 && shared[100] == 'c');

	check("unmapped", munmap(shared, size) == 0 && munmap((void *)reader, size) == 0 && munmap(whole, bigger) == 0
		&& (own == MAP_FAILED || munmap(own, PAGE) == 0));
	check("closed", close(fd) == 0);

	const int other = memfd_create("written", 0);
	char block[10000];
	memset(block, 'w', sizeof(block));
	check("written past its end", other >= 0 && write(other, block, sizeof(block)) == (long)sizeof(block)
		&& size_of(other) == (long)sizeof(block));
	check("read from the start", lseek(other, 0, SEEK_SET) == 0 && read(other, block, 3) == 3 && block[0] == 'w');
	close(other);
	write(1, failed ? "FAILED\n" : "0 failed\n", failed ? 7 : 9);
	return failed ? 1 : 42;
}
