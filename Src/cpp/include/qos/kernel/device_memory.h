#pragma once

// Devices' memory (registers in the physical address space, such as a PCI
// device's BARs) mapped into the kernel area for modules: QKernel's side
// of memory::map_device (qos/modules/memory.h), Src/cpp/kernel/memory/device_memory.cpp.
//
// Mappings go one after another into DEVICE_AREA_START..DEVICE_AREA_END
// (qos/kernel/paging.h, 32MB), uncached, writable, not executable, and stay
// (nothing is unmapped). RAM the memory map calls usable is refused: that
// is the frame allocator's.

#include "qos/qos.h"
#include "qos/abi/boot_info.h"

#include <cstdint>

namespace qos::device_memory {

// Keep the memory map (info must stay: QKernel's copy of the boot info)
QOS_CALL void init(const BootInfo &info);

// Map size bytes from physical; the virtual address of physical (the
// offset within its page kept), or 0 if it is RAM, past what
// page tables reach (frames::end_of_reach), empty or doesn't fit any more
QOS_CALL std::uintptr_t map(std::uint64_t physical, std::uint32_t size);

// The same write-combining (paging::COMBINE_WRITES), uncached where the
// processor can't
QOS_CALL std::uintptr_t map_combining(std::uint64_t physical, std::uint32_t size);

// Physically contiguous RAM for a device that reads and writes memory
// itself (DMA): size bytes rounded up to whole pages, from free frames that
// follow each other, mapped (cached, writable, not executable) in the same
// window, zeroed, for good; its address, 0 if there is no such run of
// frames or no room in the window
QOS_CALL std::uintptr_t allocate_contiguous(std::uint32_t size);

} // namespace qos::device_memory
