// The Linux system calls of the program this one runs
#pragma once

#include <cstdint>

// Where its system calls arrive: given to it as AT_SYSINFO, which the C
// libraries call instead of INT 0x80, with the same registers (EAX the
// number, EBX, ECX, EDX, ESI, EDI, EBP the arguments; the result in EAX,
// all others kept). An ordinary function call: QKernel isn't involved. An
// INT 0x80 arrives here too, passed on by QKernel (LINUX_ENTRY,
// qos/abi/syscall.h) as if it had been a call. On the program's own stack.
extern "C" void linux_system_call_entry();

namespace linux_layer::system_calls {

// The program's registers, as the entry saves them
struct Registers {
	std::uint32_t eax, ebx, ecx, edx, esi, edi, ebp, eflags;
};

} // namespace linux_layer::system_calls
