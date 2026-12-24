// The Linux system calls of the program this one runs
#pragma once

#include <cstdint>

// Where its system calls arrive. A 32-bit program gets it as AT_SYSINFO,
// which the C libraries call instead of INT 0x80, with the same registers
// (EAX the number, EBX, ECX, EDX, ESI, EDI, EBP the arguments; the result in
// EAX, all others kept): an ordinary function call, QKernel isn't involved.
// An INT 0x80 arrives here too, passed on by QKernel (LINUX_ENTRY,
// qos/abi/syscall.h) as if it had been a call. A 64-bit program makes its
// calls with SYSCALL (RAX the number, RDI, RSI, RDX, R10, R8, R9 the
// arguments; the result in RAX, RCX and R11 changed, all others kept),
// which QKernel passes on here the same way: the address to go back to at
// [RSP], the program's RSP at [RSP + 8], below its red zone. On the
// program's own stack.
extern "C" void linux_system_call_entry();

namespace linux_layer::system_calls {

// The program's registers, as the entry saves them
#if defined(__x86_64__)
struct Registers {
	std::uint64_t rax, rdi, rsi, rdx, r10, r8, r9, rflags;
};
// The registers a function keeps, which the entry puts just below
// Registers: a thread or copy made by clone starts with them too, as on
// Linux, where it gets every register (Go's clone keeps its m and function
// in R13 and R12 for the new thread)
struct CalleeSaved {
	std::uint64_t rbp, r15, r14, r13, r12, rbx;
};
#else
struct Registers {
	std::uint32_t eax, ebx, ecx, edx, esi, edi, ebp, eflags;
};
#endif

} // namespace linux_layer::system_calls
