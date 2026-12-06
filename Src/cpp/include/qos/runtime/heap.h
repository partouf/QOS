#pragma once

// For user programs (Src/user/): the heap.
//
// grow_heap is the system call underneath (qos/abi/syscall.h, GROW_HEAP);
// programs normally use malloc/free or new/delete, which the runtime's
// allocator (Src/user/runtime/heap.cpp, linked into every program) builds
// on it.

#include "qos/runtime/system_call.h"

#include <cstddef>
#include <cstdint>

namespace qos::runtime {

// Grow the program's heap by pages (4KB each, zeroed, writable); the
// address of the first new page, nullptr if refused. grow_heap(0) gives
// the current end. Consecutive calls give consecutive pages.
inline void *grow_heap(const std::uint32_t pages)
{
	const auto address = system_call(syscall::GROW_HEAP, pages);
	return address == syscall::ERROR ? nullptr : reinterpret_cast<void *>(address);
}

} // namespace qos::runtime

// The allocator: requests up to 4080 bytes, rounded up to a size class;
// bigger ones get nullptr. operator new / delete use it too (a failed new
// ends the program). noexcept, as the C library's <cstdlib> declares them
// (programs are compiled hosted, so both declarations may meet).
extern "C" void *malloc(std::size_t size) noexcept;
extern "C" void free(void *block) noexcept;
extern "C" void *calloc(std::size_t count, std::size_t size) noexcept;
extern "C" void *realloc(void *block, std::size_t size) noexcept;
