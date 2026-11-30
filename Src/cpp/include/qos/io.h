#pragma once

#include <cstdint>

// x86 port I/O
//
//   qos::outb(0x3D4, 0x0F);
//   auto status = qos::inb(0x64);
//   auto word = qos::inw(0x1F0);
namespace qos {

inline void outb(const std::uint16_t port, const std::uint8_t value)
{
	asm volatile("out dx, al" : : "d"(port), "a"(value));
}

inline std::uint8_t inb(const std::uint16_t port)
{
	std::uint8_t value;
	asm volatile("in al, dx" : "=a"(value) : "d"(port));
	return value;
}

inline void outw(const std::uint16_t port, const std::uint16_t value)
{
	asm volatile("out dx, ax" : : "d"(port), "a"(value));
}

inline std::uint16_t inw(const std::uint16_t port)
{
	std::uint16_t value;
	asm volatile("in ax, dx" : "=a"(value) : "d"(port));
	return value;
}

} // namespace qos
