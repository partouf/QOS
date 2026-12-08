#pragma once
// Physical memory for probe (physical_memory.cpp): below 4MB through
// QKernel's own mapping, above it a page at a time through
// memory::map_device, each page mapped once and kept (at most 2MB of
// pages). Aligned whole 32-bit words are read and written as words:
// devices' registers want them (the HPET).

#include <cstdint>
#include <span>

namespace probe::physical_memory {

// false if a page can't be reached (what came before it was done)
bool read(std::uint64_t physical, std::span<char> out);
bool write(std::uint64_t physical, std::span<const char> data);

} // namespace probe::physical_memory
