// The places of shared libraries (places.cpp): one per library path, shared
// by every program, each with its address and its snapshot
#pragma once

#include "qos/kernel/elf.h"
#include "qos/kernel/frames.h"
#include "qos/kernel/linker.h"
#include "qos/kernel/program.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace qos::linker::detail {

enum class State : std::uint8_t {
	UNUSED,		// no snapshot (no program uses it)
	LOADING,	// one link makes its snapshot (others wait)
	RESIDENT,	// users programs use it: its snapshot is there
	FREEING,	// its last user went: its snapshot is being freed (others wait)
};

// A library path (the path it was found at: the same file name in two
// directories is two libraries): where it goes (the same address in every program; base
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

// The places are a table that grows (qos/kernel/growing_table.h): a place
// is never moved or freed, so a pointer to one stays valid for the boot. A
// place the caller holds (LOADING, or RESIDENT with it among the users) is
// changed by nobody else.

// Claim path's place: RESIDENT (one more user: its snapshot stays while
// this link uses it), MAKE (this link makes the snapshot: LOADING), or
// FAILED (the heap is full: no new place). Waits while another link loads
// or frees it.
Claim claim_place(std::string_view path, Place *&place);

// Give a place it makes its address (the first time) for size bytes;
// false if the area is full, or the library grew since it got its address
bool assign_address(Place &place, std::uint64_t size);

// The snapshot a link made is complete: its first user is that link;
// is_checked: it was read through files that checked its signature
void settle_place(Place &place, bool is_checked);

// A link that was making the snapshot failed: what it made goes
void abandon_place(Place &place);

// One more user for each of the places (RESIDENT: a copied program uses them)
void retain_places(std::span<Place *const> held);

// One user less; the last one frees the snapshot
void drop_place(Place &place);

// The snapshot entry of the page at page in a place
frames::Frame &snapshot_of(Place &place, std::uintptr_t page);

// Give a (LOADING) place with an address its table of snapshot frames,
// all NONE, the first time; false if the heap runs out
bool has_snapshot_table(Place &place);

// Copy the page at page (in the active space) into a new frame: the
// template of a writable page. SCRATCH_PAGE: the boot processor's.
bool keep_template(frames::Frame &entry, std::uintptr_t page);

// Fill the (mapped, writable) page at page from a template
bool copy_template(frames::Frame frame, std::uintptr_t page);

} // namespace qos::linker::detail
