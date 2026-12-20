#pragma once

// Memory shared between programs (QKernel, Src/cpp/kernel/memory/shared_pages.cpp;
// Docs/SharedMemory.md): blocks of pages that several programs map, known
// by tokens. The system calls TOKEN and MAP_PAGES with a token
// (qos/abi/syscall.h) come here through qos::program.
//
//   - A token is a random number from MIN_TOKEN to MAX_TOKEN (randomness:
//     not guessable while it travels). TOKEN makes one for a new, empty
//     block (the creator's), or derives one with a lesser right from the
//     creator's (only from that one).
//   - The first program to map a token claims it: only that program maps
//     with it from then on (again too: a second mapping, a larger one).
//     Every token for another program is one derived for it.
//   - A block is whole pages. The first mapping of an empty block gives it
//     its pages; a later one maps all of them (never a part), or extends
//     the caller's mapping of it (growing the block with a writable token).
//     Its pages are USER | SHARED | BY_PROGRAM, never executable, writable
//     only with a writable token.
//   - The block lives while it is mapped somewhere: a count of mappings,
//     changed by map, unmap, copy (COPY_PROGRAM) and release (a program's
//     end). At 0 its frames are freed and its tokens forgotten. A block
//     never mapped goes with its creator.
//
// Records (blocks, tokens, mappings) are on the kernel heap, under one lock
// of their own (lock order: it, then the heap's and the frames'), held only
// to read or change them; pages are mapped and zeroed outside it. A block's
// frames change only on the boot processor (map: the system calls are
// carried out there), so map reads them there without the lock.

#include "qos/qos.h"
#include "qos/abi/syscall.h"

#include <cstdint>

namespace qos::shared_pages {

constexpr std::uint32_t MIN_TOKEN = 1000;
constexpr std::uint32_t MAX_TOKEN = 0x7FFFFFFF;

// A new token for a new, empty block of program's; NO_TOKEN if the
// generator was never seeded or memory runs out. On the boot processor.
constexpr std::uint32_t NO_TOKEN = 0;
QOS_CALL std::uint32_t make_token(std::uint32_t program);

// A new token for the block of token (a creator's token, which program
// holds: claimed it, or made it and nobody claimed it yet), with right
// (READ_ONLY or WRITABLE); NO_TOKEN if token isn't such a one or right is
// EXECUTABLE. On the boot processor.
QOS_CALL std::uint32_t derive_token(std::uint32_t program, std::uint32_t token, syscall::Protection right);

enum class Mapped : std::uint8_t {
	MAPPED,
	CLAIMED,	// another program claimed the token
	REFUSED,	// an unknown token, pages in the way, the wrong size, no memory
};

// In program's space (the active one, on the boot processor), count pages
// from address (where a program may map its own: the caller checked):
// the block of token, as the header says. Nothing changed unless MAPPED.
QOS_CALL Mapped map(std::uint32_t program, std::uintptr_t address, std::uint32_t count, std::uint32_t token);

// Whether a page of [address, address + count pages) of the active space
// is shared (from map)
QOS_CALL bool has_shared(std::uintptr_t address, std::uint32_t count);

// Unmap program's mapping that is exactly [address, address + count pages)
// in the active space, on the program's own processor; false, nothing
// changed, if no mapping of its is exactly that
QOS_CALL bool unmap(std::uint32_t program, std::uintptr_t address, std::uint32_t count);

// Whether protection is allowed on every shared page of [address,
// address + count pages) of program's: never EXECUTABLE, WRITABLE only
// with a writable token. Pages that aren't shared are the caller's to judge.
QOS_CALL bool may_protect(std::uint32_t program, std::uintptr_t address, std::uint32_t count,
	syscall::Protection protection);

// A copy of program original (COPY_PROGRAM) maps the same blocks at the
// same addresses (paging::copy_user_pages): count them for copy; false,
// nothing counted, if memory runs out
QOS_CALL bool copy(std::uint32_t original, std::uint32_t copy);

// program ended (its space is going): its mappings are gone, and the blocks
// it made and never mapped
QOS_CALL void release(std::uint32_t program);

} // namespace qos::shared_pages
