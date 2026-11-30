#pragma once

// For user programs (Src/user/): the system calls as inline functions.
// See qos/syscall.h for the numbers and what they do.
//
// A program's entry point is extern "C" void _start(), entered in ring 3
// with ESP at the top of its stack; it must end with exit().
//
// Planned (design in qos/symbols.h): lookup("testmod.add") and
// call(id, args...) to call functions that ring 0 modules export.

#include "qos/syscall.h"

#include <cstdint>
#include <string_view>

namespace qos::user {

inline std::uint32_t system_call(const std::uint32_t number, const std::uint32_t a = 0,
	const std::uint32_t b = 0, const std::uint32_t c = 0)
{
	std::uint32_t result;
	asm volatile("int 0x80" : "=a"(result) : "a"(number), "b"(a), "c"(b), "d"(c) : "memory");
	return result;
}

[[noreturn]] inline void exit(const std::uint32_t code)
{
	system_call(syscall::EXIT, code);
	__builtin_unreachable();
}

// For testing only, see DEBUG_PRINT in qos/syscall.h
inline std::uint32_t debug_print(const std::string_view text)
{
	return system_call(syscall::DEBUG_PRINT, reinterpret_cast<std::uintptr_t>(text.data()), text.size());
}

} // namespace qos::user
