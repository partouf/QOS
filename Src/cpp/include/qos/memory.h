#pragma once

#include "qos/qos.h"

#include <cstddef>
#include <cstdint>

// Direct access to physical memory (DS is flat, so addresses are linear).
// Every access goes through a volatile reference, so the compiler keeps
// each read and write exactly as written.
//
//   auto row = qos::peek(0x451);              // one byte
//   qos::poke<std::uint16_t>(0xB8000, 0x0741); // one word
namespace qos {

template <typename T = std::uint8_t>
inline volatile T &memory_loc(const std::uintptr_t addr)
{
	return *reinterpret_cast<volatile T *>(addr);
}

template <typename T = std::uint8_t>
inline T peek(const std::uintptr_t addr)
{
	return memory_loc<T>(addr);
}

template <typename T = std::uint8_t>
inline void poke(const std::uintptr_t addr, const T value)
{
	memory_loc<T>(addr) = value;
}

} // namespace qos

// The C memory functions (Src/cpp/common/memory.cpp). g++ and the freestanding
// headers call these themselves (struct copies, zeroing; std::string_view::
// find uses memchr), so they must exist with the standard C calling
// convention (arguments on the stack): extern "C", no QOS_CALL.
extern "C" {
QOS_EXPORT void *memcpy(void *dst, const void *src, std::size_t n);
QOS_EXPORT void *memmove(void *dst, const void *src, std::size_t n);
QOS_EXPORT void *memset(void *dst, int value, std::size_t n);
QOS_EXPORT int memcmp(const void *a, const void *b, std::size_t n);
QOS_EXPORT void *memchr(const void *s, int value, std::size_t n);
}
