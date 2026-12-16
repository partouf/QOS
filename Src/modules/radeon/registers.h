#pragma once
// The card's registers: 32 bits each, by their byte offset in BAR 2. The
// numbers are Linux's (drivers/gpu/drm/radeon: evergreend.h).

#include <cstdint>

namespace radeon::registers {

constexpr std::uint32_t BAR = 2;
constexpr std::uint32_t MEMORY_BAR = 0;		// the card's memory, as far as it is visible

constexpr std::uint32_t MEMORY_LOCATION = 0x2024;	// MC_VM_FB_LOCATION: where the GPU sees its memory, in 16MB: first (bits 0-15), last (16-31)
constexpr std::uint32_t MEMORY_SIZE = 0x5428;		// CONFIG_MEMSIZE: in bytes on these, in MB on cards with their own memory
constexpr std::uint32_t FLUSH_WRITES = 0x5480;		// HDP_MEM_COHERENCY_FLUSH_CNTL: 1 sends the processor's writes on to the memory

constexpr std::uint32_t NO_DEVICE = 0xFFFFFFFF;		// what a device that isn't there answers

// No member initialiser: the table of cards is zero, in .bss
struct Registers {
	std::uintptr_t mapped;

	std::uint32_t read(std::uint32_t offset) const;
	void write(std::uint32_t offset, std::uint32_t value) const;
};

} // namespace radeon::registers
