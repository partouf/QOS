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
//
// externally_visible: with link-time optimisation (modules) GCC sees every
// call it knows of inside the module, treats the function as local and
// gives it its own convention, arguments in registers (regparm); but the
// calls it generates itself later (a string_view == that isn't inlined
// becomes a call to memcmp) pass them on the stack, so the two disagree.
// Seen as called from outside, the function keeps the C convention.
#define QOS_C_LIBRARY QOS_EXPORT __attribute__((externally_visible))
extern "C" {
QOS_C_LIBRARY void *memcpy(void *dst, const void *src, std::size_t n);
QOS_C_LIBRARY void *memmove(void *dst, const void *src, std::size_t n);
QOS_C_LIBRARY void *memset(void *dst, int value, std::size_t n);
QOS_C_LIBRARY int memcmp(const void *a, const void *b, std::size_t n);
QOS_C_LIBRARY void *memchr(const void *s, int value, std::size_t n);
}
