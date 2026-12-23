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
#include <span>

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
// it made and never mapped. Held blocks (below) stay: their module frees them.
QOS_CALL void release(std::uint32_t program);

// Held blocks: the contents of a file of fs's memory layer (/tmp,
// Docs/FsLayers.md), one block per file. The module that made one holds
// it, and it lives until that module frees it (free_held): neither
// mappings nor release() end it, and no program maps it (map refuses its
// token, derive_token too). Its pages are charged to owner, the program
// whose /tmp it is: held_pages(owner) counts with its heap against the
// DATA limit (grow_heap, write_held). It grows as it is written and
// shrinks with shrink_held. Its frames may be high; it is read and written
// through SCRATCH_PAGE, so all of these but held_pages run on the boot
// processor only (the module memory hands them over), and only there do a
// held block's frames change.

// A new, empty held block charged to owner: its token, NO_TOKEN if memory
// runs out or the generator was never seeded
QOS_CALL std::uint32_t make_held(std::uint32_t owner);

// Write data at offset into the held block of token, grown with zeroed
// pages as far as needed and allowed: the bytes written (fewer when the
// caller's DATA limit, counting its heap and the owner's held pages, or the
// free frames stop it, as a full disk would; 0 for an unknown token)
QOS_CALL std::uint32_t write_held(std::uint32_t token, std::uint32_t offset, std::span<const char> data);

// Read into buffer from offset: the bytes read (up to the block's last
// page; 0 for an unknown token)
QOS_CALL std::uint32_t read_held(std::uint32_t token, std::uint32_t offset, std::span<char> buffer);

// Keep size bytes: the pages after them freed, the rest of the last page
// zeroed; false for an unknown token
QOS_CALL bool shrink_held(std::uint32_t token, std::uint32_t size);

// Free the held block of token, its frames and its token
QOS_CALL void free_held(std::uint32_t token);

// Pages of the held blocks charged to owner (any processor)
QOS_CALL std::uint32_t held_pages(std::uint32_t owner);

} // namespace qos::shared_pages
