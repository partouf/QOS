#pragma once

// For user programs (Src/user/): the heap.
//
// grow_heap is the system call underneath (qos/abi/syscall.h, GROW_HEAP);
// programs normally use malloc/free or new/delete: the C library's malloc
// (picolibc) on sbrk (Src/user/compat/posix/process/process.cpp), which builds on it. A
// program that grows the heap itself must not use malloc as well.

#include <cstdint>

namespace qos::runtime {

// Grow the program's heap by pages (4KB each, zeroed, writable); the
// address of the first new page, nullptr if refused. grow_heap(0) gives
// the current end. Consecutive calls give consecutive pages.
void *grow_heap(std::uint32_t pages);

} // namespace qos::runtime
