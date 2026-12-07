#pragma once

#include <cstdint>

// x86 port I/O
//
//   qos::outb(0x3D4, 0x0F);
//   auto status = qos::inb(0x64);
//   auto word = qos::inw(0x1F0);
//   auto dword = qos::inl(0xCFC);
//   qos::insw(0x1F0, buffer, 256);	// 256 words into buffer at once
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

inline void outl(const std::uint16_t port, const std::uint32_t value)
{
	asm volatile("out dx, eax" : : "d"(port), "a"(value));
}

inline std::uint32_t inl(const std::uint16_t port)
{
	std::uint32_t value;
	asm volatile("in eax, dx" : "=a"(value) : "d"(port));
	return value;
}

// count words from the port into buffer (rep insw: one instruction, so a
// hypervisor emulating the port moves them all in one exit, not one each)
inline void insw(const std::uint16_t port, void *buffer, std::uint32_t count)
{
	asm volatile("rep insw" : "+D"(buffer), "+c"(count) : "d"(port) : "memory");
}

// count words from buffer to the port (rep outsw)
inline void outsw(const std::uint16_t port, const void *buffer, std::uint32_t count)
{
	asm volatile("rep outsw" : "+S"(buffer), "+c"(count) : "d"(port) : "memory");
}

} // namespace qos
