#pragma once

// For user programs (Src/user/): a system call, INT 0x80 with the number in
// EAX and up to three arguments in EBX, ECX, EDX; the result comes back in
// EAX. See qos/abi/syscall.h for the numbers and what they do. The other
// qos/runtime/ headers wrap the calls a program needs (program.h, heap.h,
// events.h, module_call.h, debug.h): use those.

#include "qos/abi/syscall.h"

#include <cstdint>

namespace qos::runtime {

inline std::uint32_t system_call(const std::uint32_t number, const std::uint32_t a = 0,
	const std::uint32_t b = 0, const std::uint32_t c = 0)
{
	std::uint32_t result;
	asm volatile("int 0x80" : "=a"(result) : "a"(number), "b"(a), "c"(b), "d"(c) : "memory");
	return result;
}

} // namespace qos::runtime
