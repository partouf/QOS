/* A Linux program without a C library, for testing QOS's bin/linux: finds
   AT_SYSINFO in the auxiliary vector and makes every system call through it;
   there is no INT 0x80 in it. Prints its arguments, checks that a call
   keeps the other registers and that an unknown call is ENOSYS; exits with
   42 if all is well. Built for Linux (tools/make_test_disk.sh):
   gcc -m32 -O1 -static -no-pie -nostdlib -ffreestanding */
typedef unsigned long word;

static word entry;

static long call(word number, word a, word b, word c)
{
	long result;
	__asm__ volatile("call *%5" : "=a"(result) : "a"(number), "b"(a), "c"(b), "d"(c), "m"(entry) : "memory", "cc");
	return result;
}

static void print(const char *text)
{
	word length = 0;
	while (text[length])
		++length;
	call(4, 1, (word)text, length);
}

static int keeps_registers(void)
{
	word b = 0x11111111, c = 0x22222222, d = 0x33333333, S = 0x44444444, D = 0x55555555, number = 20;
	__asm__ volatile("call *%6" : "+a"(number), "+b"(b), "+c"(c), "+d"(d), "+S"(S), "+D"(D) : "m"(entry) : "memory", "cc");
	return b == 0x11111111 && c == 0x22222222 && d == 0x33333333 && S == 0x44444444 && D == 0x55555555 && number != 0;
}

__attribute__((used)) void start(word *stack)
{
	word count = *stack++;
	char **arguments = (char **)stack;
	stack += count + 1;
	while (*stack++)	/* the environment */
		;
	for (; stack[0]; stack += 2)
		if (stack[0] == 32)
			entry = stack[1];
	if (!entry)
		for (;;)
			__asm__ volatile("ud2");	/* no way to say so */
	print("Hello from a Linux program, through AT_SYSINFO:");
	for (word i = 0; i < count; ++i) {
		print(" ");
		print(arguments[i]);
	}
	print("\n");
	int ok = keeps_registers();
	print(ok ? "registers kept\n" : "registers NOT kept\n");
	int refused = call(511, 0, 0, 0) == -38;
	print(refused ? "unknown call: ENOSYS\n" : "unknown call: NOT ENOSYS\n");
	call(252, ok && refused ? 42 : 1, 0, 0);
}

__asm__(".globl _start\n_start:\n\tmov %esp, %eax\n\tand $-16, %esp\n\tsub $12, %esp\n\tpush %eax\n\tcall start\n");
