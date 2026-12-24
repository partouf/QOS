// The places of shared libraries (see places.h)
#include "places.h"

#include "qos/kernel/growing_table.h"
#include "qos/kernel/heap.h"
#include "qos/kernel/paging.h"
#include "qos/kernel/randomness.h"
#include "qos/memory.h"
#include "qos/spinlock.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace qos::linker::detail {

constexpr std::uint32_t FIRST_SHIFT_PAGES = 0x4000;	// 64MB
constexpr std::uint32_t GAP_PAGES = 0x100;	// 1MB

SpinLock places_lock;	// places (appending, each one's path, state, users, address), next_base; held only for short updates
constinit GrowingTable<Place> places;	// a slot per library path in use, reused once its place is forgotten
std::uintptr_t next_base = 0;	// where the next address is looked for; 0: no library placed since boot

std::string_view Place::path_view() const
{
	return {path, path_length};
}

// The place of path, nullptr if it has none (under places_lock)
Place *place_of(const std::string_view path)
{
	for (auto &place : places) {
		if (place.path != nullptr && place.path_view() == path) {
			return &place;
		}
	}
	return nullptr;
}

// A free slot, nullptr if none (under places_lock)
Place *free_slot()
{
	for (auto &place : places) {
		if (place.path == nullptr && place.state == State::UNUSED) {
			return &place;
		}
	}
	return nullptr;
}

// path's copy on the kernel heap, nullptr if the heap is full (outside the lock)
char *copy_of(const std::string_view path)
{
	auto *const copy = static_cast<char *>(heap::allocate(static_cast<std::uint32_t>(path.size())));
	if (copy != nullptr) {
		memcpy(copy, path.data(), path.size());
	}
	return copy;
}

// slot made path's place, UNUSED, without an address (under places_lock)
void take_slot(Place &slot, char *const copy, const std::string_view path)
{
	slot = Place{};
	slot.path = copy;
	slot.path_length = static_cast<std::uint32_t>(path.size());
	slot.state = State::UNUSED;
}

Claim claim_place(const std::string_view path, Place *&claimed)
{
	// what a new place needs is made outside the lock (the heap has its
	// own): path's copy, and a new slot only when no free one was found;
	// given back if another link added the path meanwhile
	char *copy = nullptr;
	GrowingTable<Place>::Entry *made = nullptr;
	for (;;) {
		std::optional<Claim> claim;
		bool is_busy = false;	// another link loads or forgets it: wait
		bool needs_slot = false;
		{
			const SpinLock::Hold hold{places_lock};
			auto *place = place_of(path);
			if (place == nullptr && copy != nullptr) {
				if (auto *const slot = free_slot()) {
					take_slot(*slot, copy, path);
					place = slot;
					copy = nullptr;
				} else if (made != nullptr) {
					take_slot(made->item, copy, path);
					places.append(*made);
					place = &made->item;
					copy = nullptr;
					made = nullptr;
				} else {
					needs_slot = true;
				}
			}
			if (place != nullptr) {
				claimed = place;
				switch (place->state) {
				case State::RESIDENT:
					++place->users;
					claim = Claim::RESIDENT;
					break;
				case State::UNUSED:
					place->state = State::LOADING;
					claim = Claim::MAKE;
					break;
				case State::LOADING:
				case State::FREEING:
					is_busy = true;
					break;
				}
			}
		}
		if (claim) {
			heap::free(copy);
			heap::free(made);
			return *claim;
		}
		if (is_busy) {
			asm volatile("pause");
		} else if (copy == nullptr && (copy = copy_of(path)) == nullptr) {
			return Claim::FAILED;
		} else if (needs_slot && (made = places.make()) == nullptr) {
			heap::free(copy);
			return Claim::FAILED;
		}
	}
}

// Whether [start, start + size) is in the library area and no place in use
// (with an address) has any of it (under places_lock)
bool is_free_range(const std::uintptr_t start, const std::uint64_t size)
{
	if (start < program::LIBRARY_START || start + size > program::LIBRARY_END) {
		return false;
	}
	for (const auto &place : places) {
		if (place.size != 0 && start < place.base + place.size && place.base < start + size) {
			return false;
		}
	}
	return true;
}

// The lowest free range of size bytes: at the area's start or right after
// a place in use; 0 if there is none (under places_lock)
std::uintptr_t lowest_free_range(const std::uint64_t size)
{
	std::uintptr_t lowest = 0;
	const auto consider = [&lowest, size](const std::uintptr_t start) {
		if ((lowest == 0 || start < lowest) && is_free_range(start, size)) {
			lowest = start;
		}
	};
	consider(program::LIBRARY_START);
	for (const auto &place : places) {
		if (place.size != 0) {
			consider(place.base + place.size);
		}
	}
	return lowest;
}

bool assign_address(Place &place, const std::uint64_t size)
{
	// at random (address space layout randomisation; the shared pages hold
	// no absolute addresses, so per program would work too, but isn't
	// done): the first up to FIRST_SHIFT_PAGES above LIBRARY_START, each
	// further one up to GAP_PAGES after the one before; once that reaches
	// the area's end, the lowest range no place in use has. Drawn before
	// the lock (the generator may reseed).
	const auto first_shift = randomness::below(FIRST_SHIFT_PAGES + 1) * paging::PAGE_SIZE;
	const auto gap = randomness::below(GAP_PAGES + 1) * paging::PAGE_SIZE;
	const SpinLock::Hold hold{places_lock};
	const auto following = next_base == 0 ? program::LIBRARY_START + first_shift : next_base + gap;
	auto base = is_free_range(following, size) ? following : lowest_free_range(size);
	if (base == 0) {
		return false;
	}
	place.base = base;
	place.size = static_cast<std::uint32_t>(size);
	next_base = std::max(next_base, base + static_cast<std::uintptr_t>(size));
	return true;
}

// Forget a place (LOADING or FREEING: this caller's alone): its snapshot's
// frames and table, then, under the lock, its address and path: the slot
// is free
void forget_place(Place &place)
{
	if (place.snapshot != nullptr) {
		for (auto &entry : std::span{place.snapshot, place.size / paging::PAGE_SIZE}) {
			if (entry != frames::Frame::NONE) {
				frames::free(entry);
			}
		}
		heap::free(place.snapshot);
	}
	char *path = nullptr;
	{
		const SpinLock::Hold hold{places_lock};
		path = place.path;
		place = Place{};
		place.state = State::UNUSED;
	}
	heap::free(path);
}

void settle_place(Place &place, const bool is_checked)
{
	const SpinLock::Hold hold{places_lock};
	place.state = State::RESIDENT;
	place.is_checked = is_checked;
	place.users = 1;
}

void abandon_place(Place &place)
{
	forget_place(place);
}

void retain_places(const std::span<Place *const> held)
{
	const SpinLock::Hold hold{places_lock};
	for (auto *const place : held) {
		++place->users;
	}
}

void drop_place(Place &place)
{
	{
		const SpinLock::Hold hold{places_lock};
		if (place.state != State::RESIDENT || place.users == 0 || --place.users != 0) {
			return;
		}
		place.state = State::FREEING;
	}
	forget_place(place);
}

frames::Frame &snapshot_of(Place &place, const std::uintptr_t page)
{
	return place.snapshot[(page - place.base) / paging::PAGE_SIZE];
}

bool has_snapshot_table(Place &place)
{
	if (place.snapshot == nullptr) {	// (a place gets one with each address: forget_place frees it)
		const auto pages = place.size / paging::PAGE_SIZE;
		auto *const table = static_cast<frames::Frame *>(heap::allocate(pages * sizeof(frames::Frame)));
		if (table == nullptr) {
			return false;
		}
		for (auto &entry : std::span{table, pages}) {
			entry = frames::Frame::NONE;
		}
		place.snapshot = table;
	}
	return true;
}

bool keep_template(frames::Frame &entry, const std::uintptr_t page)
{
	const auto frame = frames::allocate();
	if (frame == frames::Frame::NONE) {
		return false;
	}
	if (!paging::map(paging::SCRATCH_PAGE, frame, paging::WRITABLE | paging::NO_EXECUTE)) {
		frames::free(frame);
		return false;
	}
	memcpy(reinterpret_cast<void *>(paging::SCRATCH_PAGE), reinterpret_cast<const void *>(page), paging::PAGE_SIZE);
	paging::unmap(paging::SCRATCH_PAGE);
	entry = frame;
	return true;
}

bool copy_template(const frames::Frame frame, const std::uintptr_t page)
{
	if (!paging::map(paging::SCRATCH_PAGE, frame, paging::NO_EXECUTE)) {
		return false;
	}
	memcpy(reinterpret_cast<void *>(page), reinterpret_cast<const void *>(paging::SCRATCH_PAGE), paging::PAGE_SIZE);
	paging::unmap(paging::SCRATCH_PAGE);
	return true;
}

} // namespace qos::linker::detail
