#pragma once

// For user programs (Src/user/): pages at an address of the program's
// choosing, between 0x400000 (64-bit: 0x10000) and 0x10000000, and what may
// be done with them
// (the system calls MAP_PAGES, PROTECT_PAGES, UNMAP_PAGES and TOKEN,
// qos/abi/syscall.h), also shared with other programs. For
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

// Memory shared between programs (TOKEN and MAP_PAGES with a token,
// Docs/SharedMemory.md). A new token for a new block of the caller's,
// without pages until it maps them; 0 if none could be made.
[[nodiscard]] std::uint32_t make_token();

// A token for the same block with right (READ_ONLY or WRITABLE), to give
// to one other program (the first to map it claims it); 0 if token isn't a
// token from make_token that this program holds
[[nodiscard]] std::uint32_t derive_token(std::uint32_t token, syscall::Protection right);

enum class SharedMapping : std::uint8_t {
	MAPPED,
	CLAIMED,	// another program claimed the token
	REFUSED,	// an unknown token, pages taken, the wrong size, no room or memory
};

// The block of token at address: count new zeroed pages if it has none
// yet, else all of its pages (count: its size), or more pages where this
// program mapped it already (with a writable token: the block grows).
// unmap_pages gives back a whole mapping only.
[[nodiscard]] SharedMapping map_shared_pages(std::uintptr_t address, std::uint32_t count, std::uint32_t token);

} // namespace qos::runtime
