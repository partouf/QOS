/* A static glibc program for testing QOS's bin/linux: what the system calls
   for files, time, random bytes and limits give through a C library, so
   with Linux's error numbers, flags and structures. Every check holds on
   Linux as well; exits with 42 if all do. Built for Linux
   (tools/make_test_disk.sh): gcc -m32 -O1 -static */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

static int failed;

static void check(const char *what, int ok)
{
	printf("%s %s\n", ok ? "pass" : "FAIL", what);
	failed += !ok;
}

/* call must fail with this error */
#define FAILS(call, error) (errno = 0, (long)(call) == -1 && errno == (error))

static __thread int own = 7;

int main(int argc, char **argv)
{
	const char *path = "/etc/hosts";
	char text[4096], again[16], name[300];
	struct stat status;

	printf("Hello from glibc: %s, %d argument(s), %.2f\n", argv[0], argc - 1, 22 / 7.0);
	check("thread-local storage", own == 7);

	int file = open(path, O_RDONLY | O_CLOEXEC);
	check("open", file > 2);
	const long size = read(file, text, sizeof(text));
	check("read", size > 10);
	check("fstat: its size, a file", fstat(file, &status) == 0 && status.st_size == size && S_ISREG(status.st_mode));
	check("lseek and read again", lseek(file, 3, SEEK_SET) == 3 && read(file, again, 5) == 5 && memcmp(again, text + 3, 5) == 0);
	check("lseek from the end", lseek(file, -1, SEEK_END) == size - 1);
	check("close", close(file) == 0);
	check("closed: EBADF", FAILS(read(file, again, 1), EBADF));

	FILE *stream = fopen(path, "r");
	check("fopen, fgets", stream && fgets(again, 6, stream) && strlen(again) == 5 && memcmp(again, text, 5) == 0);
	check("fseek, ftell", stream && fseek(stream, 0, SEEK_END) == 0 && ftell(stream) == size);
	check("fclose", stream && fclose(stream) == 0);

	check("no such file: ENOENT", FAILS(open("/etc/nosuch", O_RDONLY), ENOENT));
	check("stat of it: ENOENT", FAILS(stat("/etc/nosuch", &status), ENOENT));
	check("there already: EEXIST (O_EXCL)", FAILS(open(path, O_RDWR | O_CREAT | O_EXCL, 0600), EEXIST));
	memset(name, 'n', sizeof(name));
	name[0] = '/';
	name[sizeof(name) - 1] = '\0';
	check("a long name: ENAMETOOLONG or ENOENT", FAILS(open(name, O_RDONLY), ENAMETOOLONG) || FAILS(open(name, O_RDONLY), ENOENT));
	check("a directory", stat("/etc", &status) == 0 && S_ISDIR(status.st_mode));
	check("access", access(path, R_OK) == 0 && FAILS(access("/etc/nosuch", F_OK), ENOENT));

	DIR *directory = opendir("/etc");
	int entries = 0, dots = 0, hosts = 0;
	for (struct dirent *entry; directory && (entry = readdir(directory)); ++entries) {
		dots += strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0 ? entry->d_type == DT_DIR : 0;
		hosts += strcmp(entry->d_name, "hosts") == 0 ? entry->d_type == DT_REG : 0;
	}
	check("readdir: . and .., hosts as a file", dots == 2 && hosts == 1 && entries > 3);
	int again_entries = 0;
	for (rewinddir(directory); readdir(directory);)
		++again_entries;
	check("rewinddir: as many again", again_entries == entries);
	const int at = dirfd(directory);
	check("fstat of it: a directory", fstat(at, &status) == 0 && S_ISDIR(status.st_mode));
	check("reading it: EISDIR", FAILS(read(at, again, 1), EISDIR));
	file = openat(at, "hosts", O_RDONLY);
	check("openat relative to it", read(file, again, 5) == 5 && memcmp(again, text, 5) == 0);
	check("O_DIRECTORY of a file: ENOTDIR", FAILS(openat(at, "hosts", O_RDONLY | O_DIRECTORY), ENOTDIR));
	close(file);
	char where[300];
	check("fchdir, getcwd", fchdir(at) == 0 && getcwd(where, sizeof(where)) && strcmp(where, "/etc") == 0 && access("hosts", R_OK) == 0);
	check("closedir, its descriptor gone", closedir(directory) == 0 && FAILS(fstat(at, &status), EBADF));
	check("opendir of nothing: ENOENT", opendir("/nosuch") == NULL && errno == ENOENT);
	check("opendir of a file: ENOTDIR", opendir(path) == NULL && errno == ENOTDIR);

	/* rmdir: on the data partition (FAT32) where there is one, and in /tmp
	   (on QOS the memory layer) */
	const char *places[] = {access("/data/test", W_OK) == 0 ? "/data/test" : "/tmp", "/tmp"};
	for (int place = 0; place < 2; ++place) {
		char directory_path[200], inside[240], what[300];
		snprintf(directory_path, sizeof(directory_path), "%s/rmdir-%d", places[place], (int)getpid());
		snprintf(inside, sizeof(inside), "%s/x", directory_path);
#define CHECK_IN(text, ok) (snprintf(what, sizeof(what), "%s, in %s", text, places[place]), check(what, ok))
		CHECK_IN("mkdir", mkdir(directory_path, 0755) == 0);
		const int made = open(inside, O_WRONLY | O_CREAT, 0600);
		close(made);
		CHECK_IN("rmdir of one with a file: ENOTEMPTY", made >= 0 && rmdir(directory_path) < 0 && errno == ENOTEMPTY);
		CHECK_IN("rmdir of a file: ENOTDIR", rmdir(inside) < 0 && errno == ENOTDIR);
		CHECK_IN("emptied", unlink(inside) == 0);
		CHECK_IN("rmdir", rmdir(directory_path) == 0);
		CHECK_IN("gone", stat(directory_path, &status) < 0 && errno == ENOENT);
		CHECK_IN("unlinkat AT_REMOVEDIR", mkdir(directory_path, 0755) == 0
			&& unlinkat(AT_FDCWD, directory_path, AT_REMOVEDIR) == 0 && stat(directory_path, &status) < 0);
	}

	/* directories in /tmp: nested, listed, renamed with what is in them */
	char top[100], nested[140], file_in[180], moved[100], moved_file[180];
	snprintf(top, sizeof(top), "/tmp/tree-%d", (int)getpid());
	snprintf(nested, sizeof(nested), "%s/b", top);
	snprintf(file_in, sizeof(file_in), "%s/f", nested);
	snprintf(moved, sizeof(moved), "/tmp/moved-%d", (int)getpid());
	snprintf(moved_file, sizeof(moved_file), "%s/b/f", moved);
	check("/tmp: nested directories", mkdir(top, 0755) == 0 && mkdir(nested, 0755) == 0);
	const int nested_file = open(file_in, O_WRONLY | O_CREAT, 0600);
	check("/tmp: a file in one", nested_file >= 0 && write(nested_file, "abc", 3) == 3);
	close(nested_file);
	DIR *listing = opendir(nested);
	struct dirent *listed_entry;
	int has_f = 0;
	while (listing != NULL && (listed_entry = readdir(listing)) != NULL) {
		has_f += strcmp(listed_entry->d_name, "f") == 0;
	}
	if (listing != NULL) {
		closedir(listing);
	}
	check("/tmp: listed", has_f == 1);
	check("/tmp: a directory renamed with what is in it", rename(top, moved) == 0 && stat(moved_file, &status) == 0
		&& status.st_size == 3 && stat(top, &status) < 0);
	snprintf(nested, sizeof(nested), "%s/b", moved);
	check("/tmp: taken apart", rmdir(moved) < 0 && errno == ENOTEMPTY && unlink(moved_file) == 0 && rmdir(nested) == 0
		&& rmdir(moved) == 0);

	const ssize_t length = readlink("/proc/self/exe", name, sizeof(name) - 1);
	name[length > 0 ? length : 0] = '\0';
	const char *base = strrchr(argv[0], '/');
	check("/proc/self/exe is this program", name[0] == '/' && strstr(name, base ? base + 1 : argv[0]) != NULL);
	file = open("/proc/self/exe", O_RDONLY);
	check("and opens as it", read(file, again, 4) == 4 && memcmp(again, "\177ELF", 4) == 0);
	close(file);

	struct timespec first, second, now;
	check("the monotonic clock goes on", clock_gettime(CLOCK_MONOTONIC, &first) == 0 && clock_gettime(CLOCK_MONOTONIC, &second) == 0
		&& (second.tv_sec > first.tv_sec || (second.tv_sec == first.tv_sec && second.tv_nsec >= first.tv_nsec)));
	check("the time is after 2025", clock_gettime(CLOCK_REALTIME, &now) == 0 && now.tv_sec > 1735689600 && time(NULL) >= now.tv_sec);
	check("no such clock: EINVAL", FAILS(clock_gettime(99, &now), EINVAL));

	unsigned char random[600] = {0}, zero[16] = {0};
	check("getrandom, also past 256 bytes", getrandom(random, sizeof(random), 0) == sizeof(random)
		&& memcmp(random, zero, 16) != 0 && memcmp(random + 584, zero, 16) != 0);
	struct rlimit limit;
	check("the stack's limit", getrlimit(RLIMIT_STACK, &limit) == 0 && limit.rlim_cur >= 65536);
	struct termios terminal;
	check("the terminal's erase character is DEL (Backspace)", !isatty(0) || (tcgetattr(0, &terminal) == 0
		&& terminal.c_cc[VERASE] == 0x7F && terminal.c_cc[VINTR] == 0x03 && terminal.c_cc[VEOF] == 0x04));

	char *memory = malloc(3000000);
	check("malloc of 3MB", memory && (memset(memory, 1, 3000000), memory[2999999] == 1));
	free(memory);
	printf("%d failed\n", failed);
	return failed ? 1 : 42;
}
