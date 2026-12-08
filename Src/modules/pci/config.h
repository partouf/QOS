#pragma once
// PCI configuration space (config.cpp), through configuration mechanism 1
// (an address written to 0xCF8, the word read from 0xCFC; every PC has
// it). Each pair of port accesses holds the configuration lock, so two
// processors can't mix their addresses.

#include <cstdint>

namespace pci::config {

constexpr std::uint32_t BUSES = 256;
constexpr std::uint32_t SLOTS = 32;
constexpr std::uint32_t FUNCTIONS = 8;
constexpr std::uint32_t SIZE = 256;	// bytes of one function's configuration space

// Whether bus, slot, function and offset are within the limits above
bool is_valid(std::uint32_t bus, std::uint32_t slot, std::uint32_t function, std::uint32_t offset);

// The 32-bit word at offset (rounded down to 4)
std::uint32_t read(std::uint32_t bus, std::uint32_t slot, std::uint32_t function, std::uint32_t offset);
void write(std::uint32_t bus, std::uint32_t slot, std::uint32_t function, std::uint32_t offset, std::uint32_t value);

} // namespace pci::config
