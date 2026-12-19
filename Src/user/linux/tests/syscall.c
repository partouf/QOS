/* A 64-bit Linux program without a C library, for testing QOS's bin/linux in
   the 64-bit image: every system call is a SYSCALL, with up to six
   arguments. Checks that a call keeps the other registers (RCX and R11
   aside), the 128 bytes below RSP (the red zone) and the SSE registers;
   that brk can be refused, mmap gives zeroed memory, arch_prctl sets FS's
   base; prints its arguments; exits with 42 if all is well, on Linux as
   well. Built for Linux (tools/make_test_disk.sh):
   gcc -O1 -static -no-pie -nostdlib -ffreestanding -mno-red-zone */
typedef unsigned long word;

static int failed;

static long call(word number, word a, word b, word c)
{
	long result;
	__asm__ volatile("syscall" : "=a"(result) : "a"(number), "D"(a), "S"(b), "d"(c) : "rcx", "r11", "memory", "cc");
	return result;
}

static long map(word length)
{
	register word flags __asm__("r10") = 0x22;	/* private and anonymous */
	register word file __asm__("r8") = (word)-1;
	register word offset __asm__("r9") = 0;
	long result;
	__asm__ volatile("syscall" : "=a"(result) : "a"(9), "D"(0), "S"(length), "d"(3), "r"(flags), "r"(file), "r"(offset)
		: "rcx", "r11", "memory", "cc");
	return result;
}

static void print(const char *text)
{
	word length = 0;
	while (text[length])
		++length;
	call(1, 1, (word)text, length);
}

static void check(const char *what, int ok)
{
	print(ok ? "pass " : "FAIL ");
	print(what);
	print("\n");
	failed += !ok;
}

/* getpid with every other register set, the red zone filled and XMM0
   holding a pattern; whether all are as they were afterwards (built with
   -mno-red-zone, so the compiler keeps nothing below RSP itself) */
__attribute__((used)) word kept[16];

static int keeps_registers(void)
{
	__asm__ volatile(
		"push %%rbx; push %%rbp; push %%r12; push %%r13; push %%r14; push %%r15\n\t"
		"mov $0x1111111111111111, %%rbx\n\t"
		"mov $0x2222222222222222, %%rbp\n\t"
		"mov $0x3333333333333333, %%rsi\n\t"
		"mov $0x4444444444444444, %%rdx\n\t"
		"mov $0x5555555555555555, %%r8\n\t"
		"mov $0x6666666666666666, %%r9\n\t"
		"mov $0x7777777777777777, %%r10\n\t"
		"mov $0x8888888888888888, %%r12\n\t"
		"mov $0x9999999999999999, %%r13\n\t"
		"mov $0xAAAAAAAAAAAAAAAA, %%r14\n\t"
		"mov $0xBBBBBBBBBBBBBBBB, %%r15\n\t"
		"mov $0xCCCCCCCCCCCCCCCC, %%rdi\n\t"
		"movq %%rbx, %%xmm0\n\t"
		"mov %%r15, -8(%%rsp)\n\t"		/* the red zone, at both ends */
		"mov %%r14, -128(%%rsp)\n\t"
		"mov $39, %%eax\n\t"
		"syscall\n\t"
		"mov %%rax, kept+0(%%rip)\n\t"
		"mov %%rbx, kept+8(%%rip)\n\t"
		"mov %%rbp, kept+16(%%rip)\n\t"
		"mov %%rsi, kept+24(%%rip)\n\t"
		"mov %%rdx, kept+32(%%rip)\n\t"
		"mov %%r8, kept+40(%%rip)\n\t"
		"mov %%r9, kept+48(%%rip)\n\t"
		"mov %%r10, kept+56(%%rip)\n\t"
		"mov %%r12, kept+64(%%rip)\n\t"
		"mov %%r13, kept+72(%%rip)\n\t"
		"mov %%r14, kept+80(%%rip)\n\t"
		"mov %%r15, kept+88(%%rip)\n\t"
		"mov %%rdi, kept+96(%%rip)\n\t"
		"mov -8(%%rsp), %%rax\n\t"
		"mov %%rax, kept+104(%%rip)\n\t"
		"mov -128(%%rsp), %%rax\n\t"
		"mov %%rax, kept+112(%%rip)\n\t"
		"movq %%xmm0, %%rax\n\t"
		"mov %%rax, kept+120(%%rip)\n\t"
		"pop %%r15; pop %%r14; pop %%r13; pop %%r12; pop %%rbp; pop %%rbx\n\t"
		: : : "rax", "rcx", "rsi", "rdx", "rdi", "r8", "r9", "r10", "r11", "xmm0", "memory", "cc");
	const word wanted[15] = {0x1111111111111111ul, 0x2222222222222222ul, 0x3333333333333333ul, 0x4444444444444444ul,
		0x5555555555555555ul, 0x6666666666666666ul, 0x7777777777777777ul, 0x8888888888888888ul, 0x9999999999999999ul,
		0xAAAAAAAAAAAAAAAAul, 0xBBBBBBBBBBBBBBBBul, 0xCCCCCCCCCCCCCCCCul, 0xBBBBBBBBBBBBBBBBul, 0xAAAAAAAAAAAAAAAAul,
		0x1111111111111111ul};
	int ok = (long)kept[0] > 0;	/* the program's number */
	for (int i = 0; i < 15; ++i)
		ok = ok && kept[1 + i] == wanted[i];
	return ok;
}

static word fs_word(void)
{
	word value;
	__asm__ volatile("mov %%fs:0, %0" : "=r"(value));
	return value;
}

__attribute__((used)) void start(word *stack)
{
	print("Hello from a 64-bit Linux program, through SYSCALL\n");
	const word count = stack[0];
	for (word i = 1; i < count; ++i) {
		print("argument: ");
		print((const char *)stack[1 + i]);
		print("\n");
	}
	check("registers, red zone and XMM0 kept", keeps_registers());
	const long end = call(12, 0, 0, 0);
	check("brk refused: the end stays", call(12, 0xFFFFFFFFFFFF0000ul, 0, 0) == end);
	const word length = 100000;
	volatile char *memory = (volatile char *)map(length);
	int ok = (word)memory < (word)-4095 && (word)memory % 4096 == 0;
	for (word i = 0; ok && i < length; i += 999) {
		ok = memory[i] == 0;
		memory[i] = 1;
	}
	check("mmap gives zeroed memory", ok);
	check("munmap", call(11, (word)memory, length, 0) == 0);
	static word block[2] = {0x123456789ABCDEF0ul, 0};
	block[1] = (word)block;
	word base = 0;
	const int set = call(158, 0x1002, (word)block, 0) == 0;	/* ARCH_SET_FS */
	check("arch_prctl: FS finds the block", set && fs_word() == block[0]);
	check("arch_prctl: ARCH_GET_FS", call(158, 0x1003, (word)&base, 0) == 0 && base == (word)block);
	check("FS's base kept over a call", call(39, 0, 0, 0) > 0 && fs_word() == block[0]);
	check("unknown call: ENOSYS", call(511, 0, 0, 0) == -38);
	call(231, failed ? 1 : 42, 0, 0);
}

__asm__(".globl _start\n_start:\n\tmov %rsp, %rdi\n\tand $-16, %rsp\n\tcall start\n");
