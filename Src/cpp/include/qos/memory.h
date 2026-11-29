#pragma once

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
