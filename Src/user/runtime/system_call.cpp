// System calls (qos/runtime/system_call.h, debug.h)
#include "qos/runtime/debug.h"
#include "qos/runtime/system_call.h"

#include <cstdint>

namespace qos::runtime {

std::uintptr_t system_call(const std::uintptr_t number, const std::uintptr_t a, const std::uintptr_t b, const std::uintptr_t c)
{
	std::uintptr_t result;
#if defined(__x86_64__)
	asm volatile("int 0x80" : "=a"(result) : "a"(number), "D"(a), "S"(b), "d"(c) : "memory");
#else
	asm volatile("int 0x80" : "=a"(result) : "a"(number), "b"(a), "c"(b), "d"(c) : "memory");
#endif
	return result;
}

std::uint32_t debug_symbols()
{
	return system_call(syscall::DEBUG_SYMBOLS);
}

bool debug_pages(const std::uint32_t number)
{
	return system_call(syscall::DEBUG_PAGES, number) != syscall::ERROR;
}

} // namespace qos::runtime
