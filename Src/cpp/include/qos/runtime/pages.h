#pragma once

// For user programs (Src/user/): pages at an address of the program's
// choosing, between 0x400000 and 0x10000000, and what may be done with them
// (the system calls MAP_PAGES, PROTECT_PAGES and UNMAP_PAGES,
// qos/abi/syscall.h). For
// code the program loads itself; ordinary memory is malloc's or new's.

#include "qos/abi/syscall.h"

#include <cstdint>

namespace qos::runtime {

constexpr std::uint32_t PAGE_SIZE = 4096;

// count new zeroed pages from address (a page's): writable, not
// executable. False if one is taken, or there is no room or memory.
[[nodiscard]] bool map_pages(std::uintptr_t address, std::uint32_t count);

// Their protection from now on; false if one isn't from map_pages, or the
// program has threads
[[nodiscard]] bool protect_pages(std::uintptr_t address, std::uint32_t count, syscall::Protection protection);

// Give them back; false, and all are still there, in the same cases
[[nodiscard]] bool unmap_pages(std::uintptr_t address, std::uint32_t count);

} // namespace qos::runtime
