/* A Linux program without a C library, for testing QOS's bin/linux: every
   system call is an INT 0x80, with up to six arguments. Checks that a call
   keeps the other registers, that brk can be refused (the end doesn't move
   to where it can't go) and that mmap2 gives zeroed memory; exits with 42 if
   all is well, on Linux as well. Built as sysinfo.c is */
typedef unsigned long word;

static int failed;

static long call(word number, word a, word b, word c)
{
	long result;
	__asm__ volatile("int $0x80" : "=a"(result) : "a"(number), "b"(a), "c"(b), "d"(c) : "memory", "cc");
	return result;
}

static long map(word length)
{
	long result;	/* read and write; private and anonymous; no file (EDI), offset 0 (EBP) */
	__asm__ volatile("push %%ebp; xor %%ebp, %%ebp; int $0x80; pop %%ebp"
		: "=a"(result) : "a"(192), "b"(0), "c"(length), "d"(3), "S"(0x22), "D"(-1) : "memory", "cc");
	return result;
}

static void print(const char *text)
{
	word length = 0;
	while (text[length])
		++length;
	call(4, 1, (word)text, length);
}

static void check(const char *what, int ok)
{
	print(ok ? "pass " : "FAIL ");
	print(what);
	print("\n");
	failed += !ok;
}

static int keeps_registers(void)
{
	word b = 0x11111111, c = 0x22222222, d = 0x33333333, S = 0x44444444, D = 0x55555555, number = 20;
	__asm__ volatile("int $0x80" : "+a"(number), "+b"(b), "+c"(c), "+d"(d), "+S"(S), "+D"(D) : : "memory", "cc");
	return b == 0x11111111 && c == 0x22222222 && d == 0x33333333 && S == 0x44444444 && D == 0x55555555 && (long)number > 0;
}

__attribute__((used)) void start(void)
{
	print("Hello from a Linux program, through INT 0x80\n");
	check("registers kept", keeps_registers());
	const long end = call(45, 0, 0, 0);
	check("brk refused: the end stays", call(45, 0xFFFF0000, 0, 0) == end);
	const word length = 100000;
	volatile char *memory = (volatile char *)map(length);
	int ok = (word)memory < (word)-4095 && (word)memory % 4096 == 0;
	for (word i = 0; ok && i < length; i += 999) {
		ok = memory[i] == 0;
		memory[i] = 1;
	}
	check("mmap2 gives zeroed memory", ok);
	check("munmap", call(91, (word)memory, length, 0) == 0);
	static char page[4096] __attribute__((aligned(4096)));
	const int locked = call(125, (word)page, 4096, 1) == 0;
	const int unlocked = call(125, (word)page, 4096, 3) == 0;
	page[0] = 1;
	check("mprotect of its own page: read only and back", locked && unlocked && page[0] == 1);
	/* where bin/linux's own code is; on Linux nothing is there */
	check("mprotect of a page that isn't its own refused", call(125, 0x400000, 4096, 3) < 0 && call(125, 0x400000, 4096, 5) < 0);
	static word block[2] = {0x12345678, 0};
	struct { word entry, base, limit, flags; } area = {(word)-1, (word)block, 0xFFFFF, 0x51};
	int area_ok = call(243, (word)&area, 0, 0) == 0 && area.entry != (word)-1;
	if (area_ok) {
		word value;
		__asm__ volatile("mov %1, %%gs; mov %%gs:0, %0" : "=r"(value) : "r"(area.entry * 8 + 3));
		area_ok = value == block[0];
	}
	check("set_thread_area: GS finds the block", area_ok);
	area.entry = 1;
	check("set_thread_area of another entry: EINVAL", call(243, (word)&area, 0, 0) == -22);
	check("unknown call: ENOSYS", call(511, 0, 0, 0) == -38);
	call(252, failed ? 1 : 42, 0, 0);
}

__asm__(".globl _start\n_start:\n\tand $-16, %esp\n\tcall start\n");
