// The places of shared libraries (see places.h)
#include "places.h"

#include "qos/kernel/growing_table.h"
#include "qos/kernel/heap.h"
#include "qos/kernel/paging.h"
#include "qos/kernel/randomness.h"
#include "qos/memory.h"
#include "qos/spinlock.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace qos::linker::detail {

constexpr std::uint32_t FIRST_SHIFT_PAGES = 0x4000;	// 64MB
constexpr std::uint32_t GAP_PAGES = 0x100;	// 1MB

SpinLock places_lock;	// places (appending, each one's state and users), next_base; held only for short updates
constinit GrowingTable<Place> places;	// one per library path loaded since boot
std::uintptr_t next_base = 0;	// 0: no library placed since boot

std::string_view Place::path_view() const
{
	return {path, path_length};
}

// The place of path, nullptr if it has none (under places_lock)
Place *place_of(const std::string_view path)
{
	for (auto &place : places) {
		if (place.path_view() == path) {
			return &place;
		}
	}
	return nullptr;
}

// A new place for path, UNUSED, not in the table yet; nullptr if the heap
// is full (outside the lock)
GrowingTable<Place>::Entry *make_place(const std::string_view path)
{
	auto *const copy = static_cast<char *>(heap::allocate(static_cast<std::uint32_t>(path.size())));
	auto *const made = copy != nullptr ? places.make() : nullptr;
	if (made == nullptr) {
		heap::free(copy);
		return nullptr;
	}
	memcpy(copy, path.data(), path.size());
	made->item.path = copy;
	made->item.path_length = static_cast<std::uint32_t>(path.size());
	made->item.state = State::UNUSED;
	return made;
}

Claim claim_place(const std::string_view path, Place *&claimed)
{
	// a new place is made outside the lock (the heap has its own), only
	// when the path has none, and given back if another link added the
	// path meanwhile
	GrowingTable<Place>::Entry *made = nullptr;
	for (;;) {
		std::optional<Claim> claim;
		bool is_busy = false;	// another link loads or frees it: wait
		{
			const SpinLock::Hold hold{places_lock};
			auto *place = place_of(path);
			if (place == nullptr && made != nullptr) {
				places.append(*made);
				place = &made->item;
				made = nullptr;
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
			if (made != nullptr) {
				heap::free(made->item.path);
				heap::free(made);
			}
			return *claim;
		}
		if (is_busy) {
			asm volatile("pause");
		} else if ((made = make_place(path)) == nullptr) {
			return Claim::FAILED;
		}
	}
}

bool assign_address(Place &place, const std::uint64_t size)
{
	// at random, once per boot (address space layout randomisation; the
	// shared pages hold no absolute addresses, so per program would work
	// too, but isn't done): the first up to FIRST_SHIFT_PAGES above
	// LIBRARY_START, each up to GAP_PAGES after the last one. Drawn before the lock (the generator may reseed).
	const auto first_shift = randomness::below(FIRST_SHIFT_PAGES + 1) * paging::PAGE_SIZE;
	const auto gap = randomness::below(GAP_PAGES + 1) * paging::PAGE_SIZE;
	const SpinLock::Hold hold{places_lock};
	if (place.size != 0) {
		return size <= place.size;
	}
	next_base = next_base == 0 ? program::LIBRARY_START + first_shift : next_base + gap;
	if (next_base + size > program::LIBRARY_END) {
		return false;
	}
	place.base = next_base;
	place.size = static_cast<std::uint32_t>(size);
	next_base += static_cast<std::uintptr_t>(size);
	return true;
}

// Free a snapshot's frames (its place is LOADING or FREEING: this
// caller's alone)
void free_snapshot(Place &place)
{
	if (place.snapshot == nullptr) {
		return;
	}
	for (auto &entry : std::span{place.snapshot, place.size / paging::PAGE_SIZE}) {
		if (entry != frames::Frame::NONE) {
			frames::free(entry);
			entry = frames::Frame::NONE;
		}
	}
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
	free_snapshot(place);
	const SpinLock::Hold hold{places_lock};
	place.state = State::UNUSED;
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
	free_snapshot(place);
	const SpinLock::Hold hold{places_lock};
	place.state = State::UNUSED;
}

frames::Frame &snapshot_of(Place &place, const std::uintptr_t page)
{
	return place.snapshot[(page - place.base) / paging::PAGE_SIZE];
}

bool has_snapshot_table(Place &place)
{
	if (place.snapshot == nullptr) {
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
