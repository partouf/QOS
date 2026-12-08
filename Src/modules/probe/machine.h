#pragma once
// The machine's registers for probe (machine.cpp): I/O ports, MSRs,
// control registers, and restarting it

#include <cstdint>

namespace probe::machine {

// width 1, 2 or 4 bytes; another width reads 0 and writes nothing
std::uint32_t port_read(std::uint16_t port, std::uint32_t width);
void port_write(std::uint16_t port, std::uint32_t width, std::uint32_t value);
std::uint64_t msr_read(std::uint32_t index);
void msr_write(std::uint32_t index, std::uint64_t value);
std::uint32_t control(std::uint32_t number);	// CR0, CR2, CR3, CR4; 0 for another

// Through the reset control register, the keyboard controller, a triple fault
[[noreturn]] void restart();

} // namespace probe::machine
