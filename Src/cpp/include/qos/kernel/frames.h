#pragma once

// Allocator for physical memory (QKernel), in 4KB frames.
//
// A frame is a 4KB piece of physical memory, the unit that paging maps
// pages onto. The allocator keeps one bit per frame of the 32-bit address
// space (1 = in use, 128KB), built from the BIOS memory map:
//   - everything starts as in use
//   - frames entirely inside a usable range become free
//   - memory below 1MB, QKernel itself (__text_start .. __bss_end, which
//     includes the page tables and this table) and the files stage 2
//     loaded (BootInfo::files) are marked in use again
//
// It hands out physical addresses only: memory above what paging maps can't
// be touched until it is mapped. allocate() and free() may be called on
// any processor at once (a spinlock, held only for the bitmap).

#include "qos/qos.h"
#include "qos/abi/boot_info.h"

#include <cstdint>

namespace qos::frames {

constexpr std::uint32_t FRAME_SIZE = 4096;

QOS_CALL void init(const BootInfo &info);

// Physical address of a free frame, now marked in use; 0 if there is none
// (frame 0 is never free, so 0 can't be a valid result)
QOS_CALL std::uintptr_t allocate();

// Physical address of count free frames that follow each other (for
// devices that read and write memory themselves, DMA), now in use; 0 if
// there is no such run. A slow search: for drivers starting, not for often.
QOS_CALL std::uintptr_t allocate_contiguous(std::uint32_t count);

// Hand a frame back (any address within it)
QOS_CALL void free(std::uintptr_t address);

std::uint32_t free_count();
std::uint32_t usable_count();	// frames that were free after init()

} // namespace qos::frames
