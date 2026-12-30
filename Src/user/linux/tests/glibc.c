/* A static glibc program for testing QOS's bin/linux: what the system calls
   for files, time, random bytes and limits give through a C library, so
   with Linux's error numbers, flags and structures. Every check holds on
   Linux as well; exits with 42 if all do. Built for Linux
   (tools/make_test_disk.sh): gcc -m32 -O1 -static */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/uio.h>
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

static volatile sig_atomic_t alarms;

static void on_alarm(int signal)
{
	(void)signal;
	++alarms;
}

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

	/* setitimer, getitimer, alarm: ITIMER_REAL raises SIGALRM (git's
	   progress display uses it) */
	struct sigaction action = {0};
	action.sa_handler = on_alarm;
	check("sigaction for SIGALRM", sigaction(SIGALRM, &action, NULL) == 0);
	struct itimerval every = {{0, 20000}, {0, 20000}}, left, before;
	check("setitimer ITIMER_REAL every 20 ms", setitimer(ITIMER_REAL, &every, NULL) == 0);
	check("getitimer: armed, its interval", getitimer(ITIMER_REAL, &left) == 0 && left.it_interval.tv_usec == 20000
		&& (left.it_value.tv_sec != 0 || left.it_value.tv_usec != 0));
	struct timespec pause_for = {0, 10000000};	/* 10 ms */
	for (int tries = 0; tries < 200 && alarms < 3; ++tries) {
		nanosleep(&pause_for, NULL);
	}
	check("SIGALRM came, again and again", alarms >= 3);
	struct itimerval off = {{0, 0}, {0, 0}};
	check("setitimer to 0: disarmed, the one before given back", setitimer(ITIMER_REAL, &off, &before) == 0
		&& before.it_interval.tv_usec == 20000);
	check("getitimer: disarmed", getitimer(ITIMER_REAL, &left) == 0 && left.it_value.tv_sec == 0 && left.it_value.tv_usec == 0);
	const int counted = alarms;
	nanosleep(&pause_for, NULL);
	nanosleep(&pause_for, NULL);
	check("no SIGALRM once disarmed", alarms == counted);
	check("setitimer: microseconds past a second refused (EINVAL)",
		FAILS(setitimer(ITIMER_REAL, &(struct itimerval){{0, 0}, {0, 1000000}}, NULL), EINVAL));
	check("alarm(100): none before", alarm(100) == 0);
	check("alarm(0): the 100 seconds left", alarm(0) == 100);

	/* links: made where the file system has them, else EPERM (Linux on
	   vfat, QOS's FAT and its own format) */
	unlink("/tmp/glibc-link-to");
	unlink("/tmp/glibc-symlink");
	int made = open("/tmp/glibc-link-from", O_CREAT | O_WRONLY, 0644);
	check("a file to link to", made > 2 && close(made) == 0);
	errno = 0;
	int linked = link("/tmp/glibc-link-from", "/tmp/glibc-link-to");
	check("link: made, or EPERM", linked == 0 || errno == EPERM);
	errno = 0;
	linked = symlink("/tmp/glibc-link-from", "/tmp/glibc-symlink");
	check("symlink: made, or EPERM", linked == 0 || errno == EPERM);
	errno = 0;
	linked = linkat(AT_FDCWD, "/tmp/glibc-link-from", AT_FDCWD, "/tmp/glibc-link-to2", 0);
	check("linkat: made, or EPERM", linked == 0 || errno == EPERM);
	errno = 0;
	linked = symlinkat("/tmp/glibc-link-from", AT_FDCWD, "/tmp/glibc-symlink2");
	check("symlinkat: made, or EPERM", linked == 0 || errno == EPERM);
	/* what is checked before the file system is asked: the same everywhere */
	check("symlink over a name that is there: EEXIST", FAILS(symlink("x", "/tmp/glibc-link-from"), EEXIST));
	check("link over a name that is there: EEXIST", FAILS(link("/tmp/glibc-link-from", "/tmp/glibc-link-from"), EEXIST));
	check("symlink into a directory that isn't there: ENOENT", FAILS(symlink("x", "/tmp/nosuch-dir/link"), ENOENT));
	check("link of a file that isn't there: ENOENT", FAILS(link("/tmp/nosuch-file", "/tmp/glibc-link-to3"), ENOENT));
	check("symlink to an empty target: ENOENT", FAILS(symlink("", "/tmp/glibc-symlink3"), ENOENT));
	unlink("/tmp/glibc-link-to");
	unlink("/tmp/glibc-link-to2");
	unlink("/tmp/glibc-symlink");
	unlink("/tmp/glibc-symlink2");
	unlink("/tmp/glibc-link-from");

	/* symbolic links on the data partition (QOS: kept by the FAT volume) or /tmp (Linux) */
	{
		const char *base = access("/data/test", W_OK) == 0 ? "/data/test" : "/tmp";
		char top[200], bin[240], tool[240], made[260], moved[260], file[280], via[280], renamed[200];
		snprintf(top, sizeof(top), "%s/links-%d", base, (int)getpid());
		snprintf(bin, sizeof(bin), "%s/.bin", top);
		snprintf(tool, sizeof(tool), "%s/tool", top);
		snprintf(file, sizeof(file), "%s/tool/run.js", top);
		snprintf(made, sizeof(made), "%s/.bin/run", top);
		snprintf(moved, sizeof(moved), "%s/.bin/run2", top);
		snprintf(renamed, sizeof(renamed), "%s-moved", top);
		mkdir(top, 0755);
		mkdir(bin, 0755);
		mkdir(tool, 0755);
		int script = open(file, O_WRONLY | O_CREAT | O_TRUNC, 0755);
		check("links: a file to link to", script >= 0 && write(script, "hello", 5) == 5 && close(script) == 0);
		check("symlink, relative as npm makes them", symlink("../tool/run.js", made) == 0);
		char target[100] = {0};
		check("readlink: the target as written", readlink(made, target, sizeof(target)) == 14 && memcmp(target, "../tool/run.js", 14) == 0);
		struct stat link_status;
		check("lstat: a link, its size the target's", lstat(made, &link_status) == 0 && S_ISLNK(link_status.st_mode) && link_status.st_size == 14);
		check("stat: what it leads to", stat(made, &link_status) == 0 && S_ISREG(link_status.st_mode) && link_status.st_size == 5);
		char through[8] = {0};
		int reading = open(made, O_RDONLY);
		check("read through the link", reading >= 0 && read(reading, through, 8) == 5 && memcmp(through, "hello", 5) == 0);
		close(reading);
		check("symlink over a link: EEXIST", FAILS(symlink("x", made), EEXIST));
		/* relative ones, from the directory changed to (git clone) or a descriptor's */
		char before[200] = {0}, relative[260], at[260];
		snprintf(relative, sizeof(relative), "%s/.bin/relative", top);
		snprintf(at, sizeof(at), "%s/.bin/at", top);
		check("chdir", getcwd(before, sizeof(before)) != NULL && chdir(top) == 0);
		check("symlink at a relative path", symlink("../tool/run.js", ".bin/relative") == 0
			&& stat(relative, &link_status) == 0 && link_status.st_size == 5);
		check("symlink at a relative path that is there: EEXIST", FAILS(symlink("x", ".bin/relative"), EEXIST));
		const int directory = open(".bin", O_RDONLY | O_DIRECTORY);
		check("symlinkat from a directory's descriptor", directory >= 0 && symlinkat("../tool/run.js", directory, "at") == 0
			&& stat(at, &link_status) == 0 && link_status.st_size == 5);
		check("link of a file at a relative path: made, or EPERM", (errno = 0, link("tool/run.js", "tool/hard")) == 0 || errno == EPERM);
		unlink("tool/hard");
		check("without a path: EFAULT", FAILS((int)syscall(SYS_symlink, "x", NULL), EFAULT)
			&& FAILS((int)syscall(SYS_symlinkat, NULL, AT_FDCWD, "x"), EFAULT));
		check("and unlinked", close(directory) == 0 && unlink(".bin/relative") == 0 && unlink(at) == 0 && chdir(before) == 0);
		check("rename of the link: the link moves", rename(made, moved) == 0 && lstat(made, &link_status) < 0
			&& lstat(moved, &link_status) == 0 && S_ISLNK(link_status.st_mode));
		check("rmdir of a directory with a link: ENOTEMPTY", FAILS(rmdir(bin), ENOTEMPTY));
		snprintf(via, sizeof(via), "%s/.bin/run2", renamed);
		check("rename of the directory takes the link along", rename(top, renamed) == 0 && readlink(via, target, sizeof(target)) == 14
			&& stat(via, &link_status) == 0 && S_ISREG(link_status.st_mode));
		check("unlink of the link: only the link goes", unlink(via) == 0 && lstat(via, &link_status) < 0);
		snprintf(file, sizeof(file), "%s/tool/run.js", renamed);
		check("the file it led to stays", stat(file, &link_status) == 0);
		unlink(file);
		snprintf(tool, sizeof(tool), "%s/tool", renamed);
		snprintf(bin, sizeof(bin), "%s/.bin", renamed);
		rmdir(tool);
		rmdir(bin);
		check("the directories removed", rmdir(renamed) == 0);
	}

	/* preadv, pwritev and their 2 forms (Node's libuv writes its compile cache with pwritev) */
	int vectored = open("/tmp/glibc-vectors", O_RDWR | O_CREAT | O_TRUNC, 0644);
	char first_part[] = "abc", second_part[] = "defg";
	struct iovec out[2] = {{first_part, 3}, {second_part, 4}};
	check("pwritev at an offset", vectored >= 0 && pwritev(vectored, out, 2, 2) == 7 && lseek(vectored, 0, SEEK_CUR) == 0);
	char read_back[9] = {0};
	struct iovec in[2] = {{read_back, 4}, {read_back + 4, 5}};
	check("preadv at an offset", preadv(vectored, in, 2, 2) == 7 && memcmp(read_back, "abcdefg", 7) == 0);
	check("pwritev2 at -1: the position, which moves", pwritev2(vectored, out, 1, -1, 0) == 3 && lseek(vectored, 0, SEEK_CUR) == 3);
	check("pwritev2 with RWF_DSYNC", pwritev2(vectored, out, 2, 0, RWF_DSYNC) == 7);
	memset(read_back, 0, sizeof(read_back));
	check("preadv2 at -1: the position", lseek(vectored, 3, SEEK_SET) == 3 && preadv2(vectored, in, 1, -1, 0) == 4
		&& memcmp(read_back, "defg", 4) == 0);
	check("preadv at a negative offset: EINVAL", FAILS(preadv(vectored, in, 1, -2), EINVAL));
	char gap[4] = {1, 1, 1, 1};
	check("pwrite past the end: the gap reads as zeros", pwrite(vectored, "z", 1, 20) == 1 && pread(vectored, gap, 4, 16) == 4
		&& gap[0] == 0 && gap[3] == 0);
	check("lseek past the end, then write", lseek(vectored, 30, SEEK_SET) == 30 && write(vectored, "y", 1) == 1
		&& lseek(vectored, 0, SEEK_END) == 31);
	int pair[2];
	check("pwritev on a pipe: ESPIPE", pipe(pair) == 0 && FAILS(pwritev(pair[1], out, 1, 0), ESPIPE));
	close(pair[0]);
	close(pair[1]);
	close(vectored);
	unlink("/tmp/glibc-vectors");

	char *memory = malloc(3000000);
	check("malloc of 3MB", memory && (memset(memory, 1, 3000000), memory[2999999] == 1));
	free(memory);
	printf("%d failed\n", failed);
	return failed ? 1 : 42;
}
