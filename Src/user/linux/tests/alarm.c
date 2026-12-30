/* Timers' signals in a program that computes, without system calls, for
   bin/linux (Docs/LinuxPrograms.md, "Timers"). Put on the test disk
   (tools/make_test_disk.sh); exits with 42 if all is well, on Linux too. */
#define _GNU_SOURCE
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/times.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int failed;
static volatile int ticks;
static volatile int is_running;
static volatile uintptr_t handler_at;

static void check(const char *what, int ok)
{
	printf("%s %s\n", ok ? "pass" : "FAIL", what);
	fflush(stdout);
	failed += !ok;
}

static void stop(int signal)
{
	(void)signal;
	is_running = 0;
}

/* Uses the registers it can, and makes system calls */
static void count(int signal)
{
	int here;
	(void)signal;
	handler_at = (uintptr_t)&here;
	__asm__ volatile("pcmpeqd %%xmm0, %%xmm0\n\tmovdqa %%xmm0, %%xmm7\n\tmovdqa %%xmm0, %%xmm15\n\tfninit" : : : "xmm0", "xmm7", "xmm15");
	if (__builtin_cpu_supports("avx")) {
		__asm__ volatile("vzeroall" : : : "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7", "xmm8", "xmm9",
			"xmm10", "xmm11", "xmm12", "xmm13", "xmm14", "xmm15");
	}
	syscall(SYS_getppid);
	++ticks;
}

static void handle(int signal, void (*handler)(int), int flags)
{
	struct sigaction action;
	memset(&action, 0, sizeof(action));
	action.sa_handler = handler;
	action.sa_flags = flags;
	sigaction(signal, &action, NULL);
}

static void every(long microseconds)
{
	const struct itimerval timer = {{0, microseconds}, {0, microseconds}};
	setitimer(ITIMER_REAL, &timer, NULL);
}

static double now(void)
{
	struct timespec time;
	clock_gettime(CLOCK_MONOTONIC, &time);
	return time.tv_sec + time.tv_nsec / 1e9;
}

/* Every register, the flags and the red zone, while `wanted` ticks come: 0
   if they are kept */
static long changed_registers(int wanted, int has_avx)
{
	static uint32_t with[16][8], after[16][8];
	static uint64_t general[16];
	for (int i = 0; i < 16 * 8; ++i) {
		with[i / 8][i % 8] = 0xA5000000u + i;
	}
	memset(after, 0, sizeof(after));
	static int until;
	until = ticks + wanted;
	__asm__ volatile(
		"test %[avx], %[avx]\n\tjz 1f\n\t"
		".irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15\n\tvmovups 32*\\n+%[with], %%ymm\\n\n\t.endr\n\tjmp 2f\n1:\n\t"
		".irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15\n\tmovups 32*\\n+%[with], %%xmm\\n\n\t.endr\n2:\n\t"
		"push %%rbp\n\tpush %%rbx\n\tpush %[avx]\n\t"
		"movq $0x1234567, -8(%%rsp)\n\tmovq $0x89ABCDE, -128(%%rsp)\n\t"
		"mov $1, %%ebx\n\tmov $2, %%ecx\n\tmov $3, %%edx\n\tmov $4, %%esi\n\tmov $5, %%edi\n\tmov $6, %%ebp\n\t"
		"mov $8, %%r8d\n\tmov $9, %%r9d\n\tmov $10, %%r10d\n\tmov $11, %%r11d\n\tmov $12, %%r12d\n\tmov $13, %%r13d\n\t"
		"mov $14, %%r14d\n\tmov $15, %%r15d\n"
		"3:\tmov %[until], %%eax\n\tcmp %%eax, ticks(%%rip)\n\tjl 3b\n\t"
		"stc\n\tsetc %%al\n\tmovzbl %%al, %%eax\n\t"
		"mov %%rax, 0+%[general]\n\tmov %%rbx, 8+%[general]\n\tmov %%rcx, 16+%[general]\n\tmov %%rdx, 24+%[general]\n\t"
		"mov %%rsi, 32+%[general]\n\tmov %%rdi, 40+%[general]\n\tmov %%rbp, 48+%[general]\n\t"
		"mov -8(%%rsp), %%rax\n\tmov %%rax, 56+%[general]\n\t"
		"mov %%r8, 64+%[general]\n\tmov %%r9, 72+%[general]\n\tmov %%r10, 80+%[general]\n\tmov %%r11, 88+%[general]\n\t"
		"mov %%r12, 96+%[general]\n\tmov %%r13, 104+%[general]\n\tmov %%r14, 112+%[general]\n\tmov %%r15, 120+%[general]\n\t"
		"mov -128(%%rsp), %%rdx\n\t"
		"pop %%rax\n\tpop %%rbx\n\tpop %%rbp\n\t"
		"sub $0x89ABCDE, %%rdx\n\tadd %%rdx, 0+%[general]\n\t"
		"test %%rax, %%rax\n\tjz 4f\n\t"
		".irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15\n\tvmovups %%ymm\\n, 32*\\n+%[after]\n\t.endr\n\tvzeroupper\n\tjmp 5f\n4:\n\t"
		".irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15\n\tmovups %%xmm\\n, 32*\\n+%[after]\n\t.endr\n5:"
		: [after] "=m"(after), [general] "+m"(general)
		: [avx] "a"((long)has_avx), [with] "m"(with), [until] "m"(until), "m"(ticks)
		: "rcx", "rdx", "rsi", "rdi", "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15", "memory", "cc", "xmm0", "xmm1", "xmm2",
		"xmm3", "xmm4", "xmm5", "xmm6", "xmm7", "xmm8", "xmm9", "xmm10", "xmm11", "xmm12", "xmm13", "xmm14", "xmm15");
	long changed = 0;
	static const uint64_t expected[16] = {1, 1, 2, 3, 4, 5, 6, 0x1234567, 8, 9, 10, 11, 12, 13, 14, 15};
	for (int i = 0; i < 16; ++i) {
		changed += general[i] != expected[i];
		changed += memcmp(with[i], after[i], has_avx ? 32 : 16) != 0;
	}
	return changed;
}

/* A sum that every wrong register shows in; calls nothing */
__attribute__((noipa)) static uint64_t compute(uint64_t rounds)
{
	uint64_t sum = 1;
	double real = 1;
	for (uint64_t i = 1; i <= rounds; ++i) {
		sum = sum * 6364136223846793005u + i;
		real = real * 0.5 + (double)(i & 7);
	}
	return sum ^ (uint64_t)(real * 1048576);
}

static __thread volatile int own_ticks;
static void count_own(int signal)
{
	(void)signal;
	++own_ticks;
}

static void *thread_with_timer(void *unused)
{
	(void)unused;
	struct sigevent event;
	memset(&event, 0, sizeof(event));
	event.sigev_notify = SIGEV_THREAD_ID;
	event.sigev_signo = SIGUSR1;
	event._sigev_un._tid = (int)syscall(SYS_gettid);
	timer_t timer;
	if (timer_create(CLOCK_REALTIME, &event, &timer) != 0) {
		return (void *)0;
	}
	const struct itimerspec setting = {{0, 5000000}, {0, 5000000}};
	timer_settime(timer, 0, &setting, NULL);
	while (own_ticks < 20) {
	}
	timer_delete(timer);
	return (void *)1;
}

static sigjmp_buf back;
static void leave(int signal)
{
	(void)signal;
	siglongjmp(back, 1);
}

int main(void)
{
	handle(SIGALRM, stop, 0);
	is_running = 1;
	double start = now();
	alarm(1);
	while (is_running) {
	}
	const double took = now() - start;
	struct tms used;
	check("times counts that second", times(&used) != -1 && used.tms_utime >= 90);
	printf("     alarm(1) after %.4f s\n", took);
	check("alarm ends a loop without system calls, in time", took > 0.99 && took < 1.1);

	const uint64_t expected = compute(100000000);
	handle(SIGALRM, count, 0);
	ticks = 0;
	every(1000);
	start = now();
	const uint64_t sum = compute(100000000);
	printf("     %d ticks in %.3f s\n", ticks, now() - start);
	check("a computation with a tick every ms: the same result", sum == expected && ticks > 10);
	check("every register, the flags and the red zone kept", changed_registers(200, __builtin_cpu_supports("avx")) == 0);
	every(50);
	check("the same, a tick every 50 us", changed_registers(2000, __builtin_cpu_supports("avx")) == 0);
	int wrong = 0;
	const int parent = getppid();
	for (int i = 0; i < 200000; ++i) {
		wrong += getppid() != parent;
	}
	check("200000 system calls with a tick every 50 us", wrong == 0);
	every(1000);

	static char other[65536];
	const stack_t alternate = {.ss_sp = other, .ss_flags = 0, .ss_size = sizeof(other)};
	sigaltstack(&alternate, NULL);
	handle(SIGALRM, count, SA_ONSTACK);
	ticks = 0;
	while (ticks < 5) {
	}
	check("the handler on its own stack (SA_ONSTACK)", handler_at >= (uintptr_t)other && handler_at < (uintptr_t)other + sizeof(other));
	handle(SIGALRM, count, 0);

	sigset_t alarms, before;
	sigemptyset(&alarms);
	sigaddset(&alarms, SIGALRM);
	sigprocmask(SIG_BLOCK, &alarms, &before);
	const int seen = ticks;
	compute(20000000);
	check("blocked: no handler", ticks == seen);
	sigprocmask(SIG_SETMASK, &before, NULL);
	check("unblocked: it runs", ticks > seen);

	int status = 0;
	pid_t child = fork();
	if (child == 0) {
		ticks = 0;
		compute(20000000);
		_exit(ticks == 0 ? 0 : 1);
	}
	waitpid(child, &status, 0);
	check("a copy (fork) has no timer", WIFEXITED(status) && WEXITSTATUS(status) == 0);
	every(0);

	int jumps = 0;
	handle(SIGALRM, leave, 0);
	for (int i = 0; i < 20; ++i) {
		if (sigsetjmp(back, 1) == 0) {
			ualarm(2000, 0);
			for (;;) {
			}
		}
		++jumps;
	}
	check("siglongjmp out of the handler, 20 times", jumps == 20);

	handle(SIGALRM, count, 0);
	alarm(1);
	check("poll ends with EINTR", poll(NULL, 0, 5000) == -1 && errno == EINTR);
	alarm(1);
	start = now();
	sigsuspend(&before);
	check("sigsuspend ends", errno == EINTR && now() - start < 2);

	child = fork();
	if (child == 0) {
		signal(SIGALRM, SIG_DFL);
		ualarm(20000, 0);
		compute(2000000000);
		_exit(1);
	}
	waitpid(child, &status, 0);
	printf("     status %x\n", status);
	check("without a handler it ends the program", (WIFSIGNALED(status) && WTERMSIG(status) == SIGALRM)
		|| (WIFEXITED(status) && WEXITSTATUS(status) == 128 + SIGALRM));

	handle(SIGUSR1, count_own, 0);
	pthread_t threads[2];
	void *results[2] = {0, 0};
	for (int i = 0; i < 2; ++i) {
		pthread_create(&threads[i], NULL, thread_with_timer, NULL);
	}
	for (int i = 0; i < 2; ++i) {
		pthread_join(threads[i], &results[i]);
	}
	check("two computing threads, each with a timer of its own", results[0] && results[1]);
	printf("%d failed\n", failed);
	return failed == 0 ? 42 : 1;
}
