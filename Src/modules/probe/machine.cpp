// The machine's registers for probe (machine.h)
#include "machine.h"

#include "qos/cpuid.h"
#include "qos/io.h"

#include <cstdint>

namespace probe::machine {

std::uint32_t port_read(const std::uint16_t port, const std::uint32_t width)
{
	switch (width) {
	case 1: return qos::inb(port);
	case 2: return qos::inw(port);
	case 4: return qos::inl(port);
	default: return 0;
	}
}

void port_write(const std::uint16_t port, const std::uint32_t width, const std::uint32_t value)
{
	switch (width) {
	case 1: qos::outb(port, static_cast<std::uint8_t>(value)); break;
	case 2: qos::outw(port, static_cast<std::uint16_t>(value)); break;
	case 4: qos::outl(port, value); break;
	default: break;
	}
}

std::uint64_t msr_read(const std::uint32_t index)
{
	return qos::cpuid::read_msr(index);
}

void msr_write(const std::uint32_t index, const std::uint64_t value)
{
	qos::cpuid::write_msr(index, value);
}

std::uint32_t control(const std::uint32_t number)
{
	std::uintptr_t value = 0;	// control registers are 64 bits in 64-bit code
	switch (number) {
	case 0: asm volatile("mov %0, cr0" : "=r"(value)); break;
	case 2: asm volatile("mov %0, cr2" : "=r"(value)); break;
	case 3: asm volatile("mov %0, cr3" : "=r"(value)); break;
	case 4: asm volatile("mov %0, cr4" : "=r"(value)); break;
	default: break;
	}
	return static_cast<std::uint32_t>(value);
}

} // namespace probe::machine
