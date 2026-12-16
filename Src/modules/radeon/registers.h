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

// The system aperture: the addresses that are the card's memory as they are,
// without page tables; in 4KB pages
constexpr std::uint32_t APERTURE_FIRST = 0x2034;	// MC_VM_SYSTEM_APERTURE_LOW_ADDR
constexpr std::uint32_t APERTURE_LAST = 0x2038;		// MC_VM_SYSTEM_APERTURE_HIGH_ADDR
constexpr std::uint32_t APERTURE_DEFAULT = 0x203C;	// MC_VM_SYSTEM_APERTURE_DEFAULT_ADDR: where an address that is none of them goes

constexpr std::uint32_t GRAPHICS_STATUS = 0x8010;	// GRBM_STATUS
constexpr std::uint32_t SYSTEM_STATUS = 0x0E50;		// SRBM_STATUS

// The copy engine ("async DMA")
namespace copy {
constexpr std::uint32_t RING_CONTROL = 0xD000;		// DMA_RB_CNTL
constexpr std::uint32_t RING_ENABLE = 1u << 0;
constexpr std::uint32_t RING_SIZE_SHIFT = 1;		// log2 of its words
constexpr std::uint32_t RING_BASE = 0xD004;		// DMA_RB_BASE: the address >> 8
constexpr std::uint32_t READ_POINTER = 0xD008;		// both in bytes from the ring's start
constexpr std::uint32_t WRITE_POINTER = 0xD00C;
constexpr std::uint32_t CONTROL = 0xD02C;		// DMA_CNTL
constexpr std::uint32_t CONTEXT_EMPTY_INTERRUPT = 1u << 28;
constexpr std::uint32_t STATUS = 0xD034;		// DMA_STATUS_REG
constexpr std::uint32_t IDLE = 1u << 0;
constexpr std::uint32_t SEMAPHORE_INCOMPLETE_TIMER = 0xD044;
constexpr std::uint32_t SEMAPHORE_FAIL_TIMER = 0xD048;
constexpr std::uint32_t MODE = 0xD0BC;			// DMA_MODE: 1 on these
} // namespace copy

constexpr std::uint32_t NO_DEVICE = 0xFFFFFFFF;		// what a device that isn't there answers

// No member initialiser: the table of cards is zero, in .bss
struct Registers {
	std::uintptr_t mapped;

	std::uint32_t read(std::uint32_t offset) const;
	void write(std::uint32_t offset, std::uint32_t value) const;
};

} // namespace radeon::registers
