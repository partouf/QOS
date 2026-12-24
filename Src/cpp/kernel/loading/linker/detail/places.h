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
	UNUSED,		// no snapshot, no address (no program uses it); with no path: a free slot
	LOADING,	// one link makes its snapshot (others wait)
	RESIDENT,	// users programs use it: its snapshot is there
	FREEING,	// its last user went: its snapshot is being freed (others wait)
};

// A library path (the path it was found at: the same file name in two
// directories is two libraries) while programs use it: where it goes (the
// same address in every program using it; base and size set by the link
// that loads it), and its snapshot: the program headers it was loaded with,
// and per page of its extent a frame (snapshot, on the kernel heap): a code
// or read-only page itself (shared), or a writable page's contents before
// relocation (its template). Only the link that holds it LOADING writes the
// snapshot; RESIDENT, nobody does. When its last user goes (or the link
// making it fails) all of it is forgotten, path and address included: the
// next load reads the file again and gets an address for its size then
// (a library replaced by a larger one included), and the slot and the
// address range serve other libraries meanwhile.
struct Place {
	char *path;	// on the kernel heap, as long as it is; nullptr: a free slot
	std::uint32_t path_length;
	std::uintptr_t base;
	std::uint32_t size;	// 0: no address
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

// The places are a table that grows (qos/kernel/growing_table.h): a slot
// is never moved or freed, but reused by another path once its place is
// forgotten. A pointer to a place is good while the caller holds it
// (LOADING, or RESIDENT with it among the users); nobody else changes it
// then.

// Claim path's place: RESIDENT (one more user: its snapshot stays while
// this link uses it), MAKE (this link makes the snapshot: LOADING), or
// FAILED (the heap is full: no new place). Waits while another link loads
// or frees it.
Claim claim_place(std::string_view path, Place *&place);

// Give a place it makes (LOADING) an address for size bytes: no range a
// place in use has; false if the library area has no such room
bool assign_address(Place &place, std::uint64_t size);

// The snapshot a link made is complete: its first user is that link;
// is_checked: it was read through files that checked its signature
void settle_place(Place &place, bool is_checked);

// A link that was making the snapshot failed: the place is forgotten
void abandon_place(Place &place);

// One more user for each of the places (RESIDENT: a copied program uses them)
void retain_places(std::span<Place *const> held);

// One user less; the last one forgets the place (snapshot, address, path)
void drop_place(Place &place);

// The snapshot entry of the page at page in a place
frames::Frame &snapshot_of(Place &place, std::uintptr_t page);

// Give a (LOADING) place with an address its table of snapshot frames,
// all NONE; false if the heap runs out
bool has_snapshot_table(Place &place);

// Copy the page at page (in the active space) into a new frame: the
// template of a writable page. SCRATCH_PAGE: the boot processor's.
bool keep_template(frames::Frame &entry, std::uintptr_t page);

// Fill the (mapped, writable) page at page from a template
bool copy_template(frames::Frame frame, std::uintptr_t page);

} // namespace qos::linker::detail
