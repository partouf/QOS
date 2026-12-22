/* perf_event_open for bin/linux (perf_events.cpp, on the module perf's
   counters): instructions and branches of a loop counted in ring 3, a
   group read at once with its ids and time, disable and reset, the task
   clock, the errors for what isn't there (another process, another
   processor, samples), running out of counters, and enable_on_exec across
   an exec. Built for the build machine and put on the test disk
   (tools/make_test_disk.sh); exits with 42 if all is well, on Linux too
   (where perf_event_paranoid allows counting one's own ring 3). */
#define _GNU_SOURCE
#include <errno.h>
#include <linux/perf_event.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <unistd.h>

#define LOOPS 1000000

static int failed;

static void check(const char *what, int ok)
{
	printf("%s %s\n", ok ? "pass" : "FAIL", what);
	failed += !ok;
}

/* ring 3 only, unless counts_kernel (then it can share what the module perf counts from boot) */
static int counts_kernel;

static int open_event(uint32_t type, uint64_t config, uint64_t flags_disabled, uint64_t read_format, int group)
{
	struct perf_event_attr attr;
	memset(&attr, 0, sizeof(attr));
	attr.size = sizeof(attr);
	attr.type = type;
	attr.config = config;
	attr.disabled = flags_disabled;
	attr.exclude_kernel = !counts_kernel;
	attr.exclude_hv = 1;
	attr.read_format = read_format;
	return (int)syscall(SYS_perf_event_open, &attr, 0, -1, group, 0);
}

static volatile uint64_t sink;

static void loop(void)
{
	for (uint64_t i = 0; i < LOOPS; i++) {
		sink += i;
	}
}

static uint64_t read_one(int fd)
{
	uint64_t value = 0;
	if (read(fd, &value, sizeof(value)) != sizeof(value)) {
		return 0;
	}
	return value;
}

static int after_exec(int fd)
{
	loop();
	uint64_t count = read_one(fd);
	printf("after exec: %llu instructions\n", (unsigned long long)count);
	check("enable_on_exec counted the new program", count >= LOOPS);
	return failed == 0 ? 42 : 1;
}

int main(int argc, char **argv)
{
	if (argc == 3 && strcmp(argv[1], "exec") == 0) {
		return after_exec(atoi(argv[2]));
	}
	/* instructions of a loop, in ring 3 */
	int instructions = open_event(PERF_TYPE_HARDWARE, PERF_COUNT_HW_INSTRUCTIONS, 1, 0, -1);
	check("instructions opened", instructions >= 0);
	if (instructions < 0) {
		printf("errno %d\n", errno);
		return 1;
	}
	check("reset", ioctl(instructions, PERF_EVENT_IOC_RESET, 0) == 0);
	check("enable", ioctl(instructions, PERF_EVENT_IOC_ENABLE, 0) == 0);
	loop();
	check("disable", ioctl(instructions, PERF_EVENT_IOC_DISABLE, 0) == 0);
	uint64_t counted = read_one(instructions);
	printf("loop of %d: %llu instructions\n", LOOPS, (unsigned long long)counted);
	check("at least one instruction per round, not ten times that", counted >= LOOPS && counted < 10ull * LOOPS * 4);
	loop();
	check("disabled: no more", read_one(instructions) == counted);
	check("reset: 0", ioctl(instructions, PERF_EVENT_IOC_RESET, 0) == 0 && read_one(instructions) == 0);
	close(instructions);	/* AMD has two general counters free: each part gives its own back */

	/* a group: cycles leading, instructions and branches, in both rings as perf stat does (AMD: one free counter needed, not three) */
	counts_kernel = 1;
	uint64_t format = PERF_FORMAT_GROUP | PERF_FORMAT_ID | PERF_FORMAT_TOTAL_TIME_ENABLED | PERF_FORMAT_TOTAL_TIME_RUNNING;
	int cycles = open_event(PERF_TYPE_HARDWARE, PERF_COUNT_HW_CPU_CYCLES, 1, format, -1);
	int group_instructions = open_event(PERF_TYPE_HARDWARE, PERF_COUNT_HW_INSTRUCTIONS, 0, format, cycles);
	int branches = open_event(PERF_TYPE_HARDWARE, PERF_COUNT_HW_BRANCH_INSTRUCTIONS, 0, format, cycles);
	check("group opened", cycles >= 0 && group_instructions >= 0 && branches >= 0);
	uint64_t ids[3] = {0};
	check("ids", ioctl(cycles, PERF_EVENT_IOC_ID, &ids[0]) == 0 && ioctl(group_instructions, PERF_EVENT_IOC_ID, &ids[1]) == 0
		&& ioctl(branches, PERF_EVENT_IOC_ID, &ids[2]) == 0 && ids[0] != ids[1] && ids[1] != ids[2]);
	check("group enabled", ioctl(cycles, PERF_EVENT_IOC_ENABLE, PERF_IOC_FLAG_GROUP) == 0);
	loop();
	check("group disabled", ioctl(cycles, PERF_EVENT_IOC_DISABLE, PERF_IOC_FLAG_GROUP) == 0);
	uint64_t values[3 + 3 * 2];
	ssize_t size = read(cycles, values, sizeof(values));
	check("group read", size == (ssize_t)sizeof(values) && values[0] == 3);
	printf("group: %llu cycles, %llu instructions, %llu branches, %llu ns\n", (unsigned long long)values[3],
		(unsigned long long)values[5], (unsigned long long)values[7], (unsigned long long)values[1]);
	check("group ids in order", values[4] == ids[0] && values[6] == ids[1] && values[8] == ids[2]);
	check("group counted", values[3] > 0 && values[5] >= LOOPS && values[7] >= LOOPS && values[1] > 0 && values[1] == values[2]);
	check("too small a buffer", read(cycles, values, 8) == -1 && errno == ENOSPC);
	close(branches);
	close(group_instructions);
	close(cycles);
	counts_kernel = 0;

	/* the task clock */
	int clock = open_event(PERF_TYPE_SOFTWARE, PERF_COUNT_SW_TASK_CLOCK, 0, 0, -1);
	loop();
	uint64_t nanoseconds = read_one(clock);
	printf("task clock: %llu ns\n", (unsigned long long)nanoseconds);
	check("task clock", clock >= 0 && nanoseconds > 0);

	/* what isn't there */
	struct perf_event_attr attr;
	memset(&attr, 0, sizeof(attr));
	attr.size = sizeof(attr);
	attr.type = PERF_TYPE_HARDWARE;
	attr.config = PERF_COUNT_HW_INSTRUCTIONS;
	attr.exclude_kernel = 1;
	attr.sample_period = 100000;
	check("samples: EOPNOTSUPP", syscall(SYS_perf_event_open, &attr, 0, -1, -1, 0) == -1 && errno == EOPNOTSUPP);
	attr.sample_period = 0;
	int own_cpu = sched_getcpu();
	long own = syscall(SYS_perf_event_open, &attr, 0, own_cpu, -1, 0);
	check("its own processor by number", own_cpu >= 0 && own >= 0);
	close((int)own);
	check("another process: ESRCH", syscall(SYS_perf_event_open, &attr, 999999, -1, -1, 0) == -1 && errno == ESRCH);

	/* running out: distinct raw events until there is no counter left */
	int raw[16];
	int opened = 0;
	for (; opened < 16; opened++) {
		raw[opened] = open_event(PERF_TYPE_RAW, 0x00C2 + 0x100 * (opened + 1), 0, 0, -1);
		if (raw[opened] < 0) {
			break;
		}
	}
	printf("raw events opened: %d, then errno %d\n", opened, errno);
	check("running out: ENOSPC", opened < 16 && errno == ENOSPC);
	for (int i = 0; i < opened; i++) {
		close(raw[i]);
	}
	int again = open_event(PERF_TYPE_RAW, 0x01C2, 0, 0, -1);
	check("free again after close", again >= 0);
	close(again);

	/* enable_on_exec */
	memset(&attr, 0, sizeof(attr));
	attr.size = sizeof(attr);
	attr.type = PERF_TYPE_HARDWARE;
	attr.config = PERF_COUNT_HW_INSTRUCTIONS;
	attr.exclude_kernel = 1;
	attr.disabled = 1;
	attr.enable_on_exec = 1;
	int on_exec = (int)syscall(SYS_perf_event_open, &attr, 0, -1, -1, 0);
	check("enable_on_exec opened", on_exec >= 0);
	check("not counting before exec", read_one(on_exec) == 0);
	if (failed != 0) {
		return 1;
	}
	char number[16];
	snprintf(number, sizeof(number), "%d", on_exec);
	fflush(stdout);
	execl("/proc/self/exe", argv[0], "exec", number, (char *)NULL);
	execl(argv[0], argv[0], "exec", number, (char *)NULL);
	check("exec", 0);
	return 1;
}
