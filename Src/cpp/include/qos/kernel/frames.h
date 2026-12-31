#pragma once

// Allocator for physical memory (QKernel), in 4KB frames.
//
// A frame is a 4KB piece of physical memory, the unit that paging maps
// pages onto. It is named by its number (Frame), never by its address: that
// may be above 4GB, which 32 bits can't hold. Only paging.cpp makes entries,
// and so 64-bit addresses, of it. A frame can't be touched until it is mapped.
//
// There are two kinds of memory (Docs/HighMemory.md): low, below 4GB, and high,
// above it. High frames are only for what the processor reaches through page
// tables: programs' pages. Devices, page tables and the kernel's own memory
// get low ones. Each kind has a list, one bit per frame (1 = in use), built
// from the BIOS memory map:
//   - everything starts as in use
//   - frames entirely inside a usable range become free
//   - memory below 1MB, QKernel itself (__text_start .. __bss_end, which
//     includes the page tables and the low list) and the files stage 2
//     loaded (BootInfo::files) are marked in use again
//
// Everything here may be called on any processor at once (a spinlock, held
// only for the lists).

#include "qos/qos.h"
#include "qos/abi/boot_info.h"

#include <cstdint>

namespace qos::frames {

constexpr std::uint32_t FRAME_SIZE = 4096;

// The number of a frame: its physical address / FRAME_SIZE
enum class Frame : std::uint32_t {
	NONE = 0,	// frame 0 is never handed out
};

// The frame at a physical address (any in it)
constexpr Frame frame_at(const std::uint64_t address) { return static_cast<Frame>(address / FRAME_SIZE); }
// The count-th after frame
constexpr Frame after(const Frame frame, const std::uint32_t count)
{
	return static_cast<Frame>(static_cast<std::uint32_t>(frame) + count);
}
// The physical address of a low frame; 0 for a high one, which has none of 32 bits
constexpr std::uintptr_t low_address(const Frame frame)
{
	constexpr std::uint32_t LOW_FRAMES = 0x100000000ull / FRAME_SIZE;
	const auto number = static_cast<std::uint32_t>(frame);
	return number < LOW_FRAMES ? number * FRAME_SIZE : 0;
}

// What lies behind the highest address an entry can have: the processor's
// physical address bits (CPUID 0x80000008, else 36 with PAE), and frame
// numbers of 32 bits
QOS_CALL std::uint64_t end_of_reach();

// The low list
QOS_CALL void init(const BootInfo &info);
// The high one, as long as the memory needs: once device_memory works, which
// gives the memory for it
QOS_CALL void init_high(const BootInfo &info);

// A free frame, now in use: a high one while there are, else a low one; NONE
// if there is none. For programs' pages
QOS_CALL Frame allocate();
// A low one: for everything else
QOS_CALL Frame allocate_low();

// count free low frames that follow each other (for devices that read and
// write memory themselves, DMA), now in use: the first; NONE if there is no
// such run. A slow search: for drivers starting, not for often.
QOS_CALL Frame allocate_contiguous(std::uint32_t count);

// Hand a frame back
QOS_CALL void free(Frame frame);

std::uint32_t free_count();		// of both kinds
std::uint32_t free_low_count();
std::uint32_t usable_count();	// frames that were free after init() and init_high()

} // namespace qos::frames
