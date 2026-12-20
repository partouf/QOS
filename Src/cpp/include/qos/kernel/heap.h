#pragma once

// The kernel heap (QKernel, Src/cpp/kernel/memory/heap.cpp): memory for QKernel
// and, through QKernel's module memory (qos/modules/memory.h), for the
// modules (their operator new: std::string, std::vector, ...). It lies in
// [paging::KERNEL_HEAP_START, KERNEL_HEAP_END) of the kernel area, which
// every address space shares.
//
//   - Pages are mapped from free frames as the heap grows at its top, and
//     never unmapped: another processor could still have the old
//     translation (no TLB shootdown yet). Freed memory goes back to the
//     heap, not to the frames.
//   - Blocks are 16-byte aligned, each after a 16-byte header with its
//     size and the size of the block before it, so a freed block joins
//     free neighbours on both sides. Free blocks are on a list; an
//     allocation takes the first that is big enough (first fit) and splits
//     it, or grows the heap.
//   - One lock, the heap's own, held for one allocation or free (with
//     interrupts off, so an interrupt handler may allocate too).

#include "qos/qos.h"

#include <cstdint>

namespace qos::heap {

// A block of at least size bytes (size 0: the smallest), 16-byte aligned;
// nullptr if the heap's area or the frames run out
QOS_CALL void *allocate(std::uint32_t size);

// Give back a block from allocate (nullptr: nothing)
QOS_CALL void free(void *block);

// Bytes in use (blocks with their headers), and bytes mapped
QOS_CALL std::uint32_t used();
QOS_CALL std::uint32_t mapped();

// Register the module memory's exports (Src/cpp/kernel/modules/memory_module.cpp)
QOS_CALL bool register_exports();

} // namespace qos::heap
