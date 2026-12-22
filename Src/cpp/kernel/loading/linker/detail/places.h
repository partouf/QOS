// The places of shared libraries (places.cpp): one per library path, shared
// by every program, each with its address and its snapshot
#pragma once

#include "qos/kernel/elf.h"
#include "qos/kernel/frames.h"
#include "qos/kernel/program.h"

#include <cstdint>
#include <string_view>

namespace qos::linker::detail {

enum class State : std::uint8_t {
	UNUSED,		// no snapshot (no program uses it)
	LOADING,	// one link makes its snapshot (others wait)
	RESIDENT,	// users programs use it: its snapshot is there
	FREEING,	// its last user went: its snapshot is being freed (others wait)
};

// A library path: where it goes (the same address in every program; base
// and size are set once, with the first load), and its snapshot: the
// program headers it was loaded with, and per page of its extent a frame
// (snapshot, on the kernel heap, made with its address and kept for the
// boot, as the size is): a code or read-only page itself (shared), or a
// writable page's contents before relocation (its template). Only the link
// that holds it LOADING writes the snapshot; RESIDENT, nobody does.
struct Place {
	char *path;	// on the kernel heap, as long as it is; kept for the boot as the place is
	std::uint32_t path_length;
	std::uintptr_t base;
	std::uint32_t size;	// 0: no address yet
	frames::Frame *snapshot;	// size / PAGE_SIZE entries; nullptr: none yet
	State state;
	// Its snapshot was made through files that checked its signature
	// (qos/kernel/signatures.h); set with RESIDENT, under the lock
	bool is_checked;
	std::uint32_t users;
	elf::ProgramHeader headers[program::MAX_PROGRAM_HEADERS];
	std::uint32_t header_count;

	std::string_view path_view() const;
};

enum class Claim { RESIDENT, MAKE, FAILED };

// The place at index, which the caller holds (LOADING, or RESIDENT with it
// among the users): nobody else changes it
Place &place_at(std::uint32_t index);

// Claim path's place: RESIDENT (one more user: its snapshot stays while
// this link uses it), MAKE (this link makes the snapshot: LOADING), or
// FAILED (the table is full). Waits while another link loads or frees it.
Claim claim_place(std::string_view path, std::uint32_t &index);

// Give a place it makes its address (the first time) for size bytes;
// false if the area is full, or the library grew since it got its address
bool assign_address(std::uint32_t index, std::uint64_t size);

// The snapshot a link made is complete: its first user is that link;
// is_checked: it was read through files that checked its signature
void settle_place(std::uint32_t index, bool is_checked);

// A link that was making the snapshot failed: what it made goes
void abandon_place(std::uint32_t index);

// One more user for each of count places (RESIDENT: a copied program uses them)
void retain_places(const std::uint8_t *held, std::uint32_t count);

// One user less; the last one frees the snapshot
void drop_place(std::uint32_t index);

// The snapshot entry of the page at page in a place whose base is base
frames::Frame &snapshot_of(std::uint32_t place, std::uintptr_t base, std::uintptr_t page);

// Give a (LOADING) place with an address its table of snapshot frames,
// all NONE, the first time; false if the heap runs out
bool has_snapshot_table(Place &place);

// Copy the page at page (in the active space) into a new frame: the
// template of a writable page. SCRATCH_PAGE: the boot processor's.
bool keep_template(frames::Frame &entry, std::uintptr_t page);

// Fill the (mapped, writable) page at page from a template
bool copy_template(frames::Frame frame, std::uintptr_t page);

} // namespace qos::linker::detail
