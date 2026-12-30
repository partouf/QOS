// A copy of the running program (qos::runtime::copy, qos/runtime/programs.h)
#include "qos/runtime/programs.h"
#include "qos/abi/syscall.h"
#include "qos/runtime/floating_point.h"
#include "qos/runtime/program.h"
#include "qos/runtime/system_call.h"

#include <alloca.h>
#include <cstdint>
#include <expected>

namespace qos::runtime::crt0 {
void become_copy_of(std::uint32_t original);	// crt0.cpp
}

namespace qos::runtime::copying {

// COPY_PROGRAM with sharing: its answer, and 0 in the copy, which starts
// behind the call with the registers a function must keep, from the stack
// (the same address in its own memory). The call's arguments: where to
// resume, the stack there, the sharing (32-bit: EBX, ECX, EDX; 64-bit: RDI,
// RSI, RDX, the sharing coming in EDI)
[[gnu::naked, gnu::noinline]] std::uint32_t copy_here(std::uint32_t)
{
#if defined(__x86_64__)
	asm volatile(
		"push rbp\n\t"
		"push rbx\n\t"
		"push r12\n\t"
		"push r13\n\t"
		"push r14\n\t"
		"push r15\n\t"
		"mov edx, edi\n\t"
		"mov eax, %0\n\t"
		"lea rdi, [rip + 1f]\n\t"
		"mov rsi, rsp\n\t"
		"int 0x80\n\t"
		"jmp 2f\n"
		"1:\n\t"
		"xor eax, eax\n"
		"2:\n\t"
		"pop r15\n\t"
		"pop r14\n\t"
		"pop r13\n\t"
		"pop r12\n\t"
		"pop rbx\n\t"
		"pop rbp\n\t"
		"ret"
		: : "i"(syscall::COPY_PROGRAM));
#else
	asm volatile(
		"push ebp\n\t"
		"push ebx\n\t"
		"push esi\n\t"
		"push edi\n\t"
		"mov edx, [esp + 20]\n\t"
		"mov eax, %0\n\t"
		"mov ebx, offset 1f\n\t"
		"mov ecx, esp\n\t"
		"int 0x80\n\t"
		"jmp 2f\n"
		"1:\n\t"
		"xor eax, eax\n"
		"2:\n\t"
		"pop edi\n\t"
		"pop esi\n\t"
		"pop ebx\n\t"
		"pop ebp\n\t"
		"ret"
		: : "i"(syscall::COPY_PROGRAM));
#endif
}

} // namespace qos::runtime::copying

namespace qos::runtime {

std::expected<std::uint32_t, run::Result> copy(const run::Sharing sharing)
{
	detail::flush_streams();	// else both would write what is in them
	const auto original = system_call(syscall::PROGRAM);
	auto *const registers = alloca(floating_point::room());	// a program starts without them
	floating_point::save(registers);
	const auto answer = copying::copy_here(static_cast<std::uint32_t>(sharing));
	if ((answer & run::NO_COPY) != 0) {
		return std::unexpected{static_cast<run::Result>(answer & ~run::NO_COPY)};
	}
	if (answer == 0) {
		floating_point::restore(registers);
		crt0::become_copy_of(original);
	}
	return answer;
}

} // namespace qos::runtime
