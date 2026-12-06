// System calls (qos/runtime/system_call.h, debug.h)
#include "qos/runtime/debug.h"
#include "qos/runtime/system_call.h"

#include <cstdint>

namespace qos::runtime {

std::uint32_t system_call(const std::uint32_t number, const std::uint32_t a, const std::uint32_t b, const std::uint32_t c)
{
	std::uint32_t result;
	asm volatile("int 0x80" : "=a"(result) : "a"(number), "b"(a), "c"(b), "d"(c) : "memory");
	return result;
}

std::uint32_t debug_symbols()
{
	return system_call(syscall::DEBUG_SYMBOLS);
}

} // namespace qos::runtime
