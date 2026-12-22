// The places of shared libraries (see places.h)
#include "places.h"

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

constexpr std::uint32_t MAX_PLACES = 32;	// library paths that have a place
constexpr std::uint32_t FIRST_SHIFT_PAGES = 0x4000;	// 64MB
constexpr std::uint32_t GAP_PAGES = 0x100;	// 1MB

SpinLock places_lock;	// places[], place_count, next_base; held only for short updates
Place places[MAX_PLACES];
std::uint32_t place_count;
std::uintptr_t next_base = 0;	// 0: no library placed since boot

std::string_view Place::path_view() const
{
	return {path, path_length};
}

Place &place_at(const std::uint32_t index)
{
	return places[index];
}

Claim claim_place(const std::string_view path, std::uint32_t &index)
{
	// a copy for a new place, made before the lock (given back if the path has one)
	auto *const copy = static_cast<char *>(heap::allocate(static_cast<std::uint32_t>(path.size())));
	if (copy == nullptr) {
		return Claim::FAILED;
	}
	memcpy(copy, path.data(), path.size());
	bool is_copy_used = false;
	// the claim, or nothing while another link loads or frees the place
	const auto try_claim = [&]() -> std::optional<Claim> {
		const SpinLock::Hold hold{places_lock};
		std::uint32_t i = 0;
		while (i < place_count && places[i].path_view() != path) {
			++i;
		}
		if (i == place_count) {
			if (place_count == MAX_PLACES) {
				return Claim::FAILED;
			}
			auto &place = places[place_count++];
			place.path = copy;
			place.path_length = static_cast<std::uint32_t>(path.size());
			place.state = State::UNUSED;
			is_copy_used = true;
		}
		index = i;
		switch (places[i].state) {
		case State::RESIDENT:
			++places[i].users;
			return Claim::RESIDENT;
		case State::UNUSED:
			places[i].state = State::LOADING;
			return Claim::MAKE;
		case State::LOADING:
		case State::FREEING:
			break;	// another link's: wait for it
		}
		return std::nullopt;
	};
	std::optional<Claim> claim;
	while (!(claim = try_claim())) {
		asm volatile("pause");
	}
	if (!is_copy_used) {
		heap::free(copy);
	}
	return *claim;
}

bool assign_address(const std::uint32_t index, const std::uint64_t size)
{
	// at random, once per boot (address space layout randomisation; the
	// shared pages hold no absolute addresses, so per program would work
	// too, but isn't done): the first up to FIRST_SHIFT_PAGES above
	// LIBRARY_START, each up to GAP_PAGES after the last one. Drawn before the lock (the generator may reseed).
	const auto first_shift = randomness::below(FIRST_SHIFT_PAGES + 1) * paging::PAGE_SIZE;
	const auto gap = randomness::below(GAP_PAGES + 1) * paging::PAGE_SIZE;
	const SpinLock::Hold hold{places_lock};
	auto &place = places[index];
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
void free_snapshot(const std::uint32_t index)
{
	auto &place = places[index];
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

void settle_place(const std::uint32_t index, const bool is_checked)
{
	const SpinLock::Hold hold{places_lock};
	places[index].state = State::RESIDENT;
	places[index].is_checked = is_checked;
	places[index].users = 1;
}

void abandon_place(const std::uint32_t index)
{
	free_snapshot(index);
	const SpinLock::Hold hold{places_lock};
	places[index].state = State::UNUSED;
}

void retain_places(const std::uint8_t *held, const std::uint32_t count)
{
	const SpinLock::Hold hold{places_lock};
	for (std::uint32_t i = 0; i < count; ++i) {
		++places[held[i]].users;
	}
}

void drop_place(const std::uint32_t index)
{
	{
		const SpinLock::Hold hold{places_lock};
		auto &place = places[index];
		if (place.state != State::RESIDENT || place.users == 0 || --place.users != 0) {
			return;
		}
		place.state = State::FREEING;
	}
	free_snapshot(index);
	const SpinLock::Hold hold{places_lock};
	places[index].state = State::UNUSED;
}

frames::Frame &snapshot_of(const std::uint32_t place, const std::uintptr_t base, const std::uintptr_t page)
{
	return places[place].snapshot[(page - base) / paging::PAGE_SIZE];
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
