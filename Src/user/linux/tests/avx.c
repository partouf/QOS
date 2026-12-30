/* AVX's registers in a Linux program for bin/linux (Docs/Avx.md): kept by
   system calls, by a system call that a signal handler using them and
   making system calls comes into, by fork in the copy, and by threads
   giving way to each other. Put on the test disk (tools/make_test_disk.sh);
   exits with 42 if all is well, on Linux too, and with 77 without AVX. */
#define _GNU_SOURCE
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

typedef struct {
	uint32_t words[16][8];
} Registers;

#define ALL "0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15"
#define CHANGED "rcx", "r11", "memory", "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7", \
	"xmm8", "xmm9", "xmm10", "xmm11", "xmm12", "xmm13", "xmm14", "xmm15"

static int failed;

static void check(const char *what, int ok)
{
	printf("%s %s\n", ok ? "pass" : "FAIL", what);
	fflush(stdout);
	failed += !ok;
}

static void fill(Registers *registers, uint32_t value)
{
	for (uint32_t i = 0; i < 16 * 8; ++i) {
		registers->words[i / 8][i % 8] = value << 16 | i;
	}
}

/* A system call with the registers loaded from `with` just before it and
   stored into `after` right behind it */
static long call_with(const Registers *with, Registers *after, long number, long a, long b)
{
	long result = number;
	__asm__ volatile(
		".irp n, " ALL "\n\tvmovups 32*\\n(%[with]), %%ymm\\n\n\t.endr\n\t"
		"syscall\n\t"
		".irp n, " ALL "\n\tvmovups %%ymm\\n, 32*\\n(%[after])\n\t.endr\n\t"
		"vzeroupper"
		: "+a"(result) : [with] "r"(with), [after] "r"(after), "D"(a), "S"(b) : CHANGED);
	return result;
}

static int is_kept(uint32_t value, long number, long a, long b)
{
	Registers with, after;
	fill(&with, value);
	memset(&after, 0, sizeof(after));
	call_with(&with, &after, number, a, b);
	return memcmp(&with, &after, sizeof(with)) == 0;
}

static volatile int handled;
static volatile int kept_in_handler;

static void handler(int signal)
{
	char text[2000];	/* deep, and calls of its own */
	memset(text, signal, sizeof(text));
	kept_in_handler = is_kept(0x7777, SYS_getpid, 0, 0);
	write(1, "in the handler\n", 15);
	for (int i = 0; i < 20; ++i) {
		getppid();
	}
	handled += text[sizeof(text) - 1] == signal;
}

static void *gives_way(void *argument)
{
	uintptr_t wrong = 0;
	for (int i = 0; i < 300; ++i) {
		wrong += !is_kept((uint32_t)(uintptr_t)argument, i % 50 == 49 ? SYS_getppid : SYS_sched_yield, 0, 0);
	}
	return (void *)wrong;
}

int main(void)
{
	if (!__builtin_cpu_supports("avx")) {
		puts("no AVX here");
		return 77;
	}
	check("a system call keeps them", is_kept(1, SYS_getpid, 0, 0));

	const struct sigaction action = {.sa_handler = handler};
	sigaction(SIGUSR1, &action, NULL);
	check("a system call with a handler in it too", is_kept(2, SYS_kill, getpid(), SIGUSR1));
	check("the handler ran", handled == 1);
	check("its own calls keep them", kept_in_handler);
	static char stack[65536];
	const stack_t alternate = {.ss_sp = stack, .ss_size = sizeof(stack)};
	const struct sigaction on_stack = {.sa_handler = handler, .sa_flags = SA_ONSTACK};
	sigaltstack(&alternate, NULL);
	sigaction(SIGUSR2, &on_stack, NULL);
	check("with a handler on a stack of its own", is_kept(3, SYS_kill, getpid(), SIGUSR2) && handled == 2);

	Registers with, after;
	fill(&with, 4);
	memset(&after, 0, sizeof(after));
	const long child = call_with(&with, &after, SYS_fork, 0, 0);
	const int same = memcmp(&with, &after, sizeof(with)) == 0;
	if (child == 0) {
		_exit(same ? 5 : 6);
	}
	int status = 0;
	waitpid((pid_t)child, &status, 0);
	check("fork keeps them", same);
	check("and in the copy", WIFEXITED(status) && WEXITSTATUS(status) == 5);

	pthread_t threads[4];
	uintptr_t wrong = 0;
	for (uintptr_t i = 0; i < 4; ++i) {
		if (pthread_create(&threads[i], NULL, gives_way, (void *)(i + 16)) != 0) {
			threads[i] = 0;
			++wrong;
		}
	}
	for (int i = 0; i < 4; ++i) {
		void *result = NULL;
		if (threads[i] != 0) {
			pthread_join(threads[i], &result);
			wrong += (uintptr_t)result;
		}
	}
	check("threads keep their own", wrong == 0);
	printf("%d failed\n", failed);
	return failed == 0 ? 42 : 1;
}
