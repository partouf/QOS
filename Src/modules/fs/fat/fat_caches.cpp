// What a FAT volume remembers between calls (see fat_caches.h)
#include "fat/fat_caches.h"

#include "qos/memory.h"

#include <cstdint>
#include <string_view>

namespace fs::fat {

std::uint32_t ChainPositions::generation() const
{
	const qos::SpinLock::HoldKeepingInterrupts hold{lock_};
	return generation_;
}

void ChainPositions::nearest(const std::uint32_t first, const std::uint32_t index, std::uint32_t &at_index,
	std::uint32_t &at_cluster)
{
	at_index = 0;
	at_cluster = first;
	const qos::SpinLock::HoldKeepingInterrupts hold{lock_};
	for (const auto &position : positions_) {
		if (position.first == first && first != 0 && position.index <= index && position.index > at_index) {
			at_index = position.index;
			at_cluster = position.cluster;
		}
	}
}

void ChainPositions::remember(const std::uint32_t first, const std::uint32_t index, const std::uint32_t cluster,
	const std::uint32_t generation)
{
	if (first == 0 || index == 0) {
		return;	// an empty file, or its first cluster: nothing to save
	}
	const qos::SpinLock::HoldKeepingInterrupts hold{lock_};
	if (generation != generation_) {
		return;
	}
	// one position per chain (the latest: a file is mostly read or written
	// on from where it was), else the next place round
	for (auto &position : positions_) {
		if (position.first == first) {
			position = Position{first, index, cluster};
			return;
		}
	}
	positions_[next_] = Position{first, index, cluster};
	next_ = (next_ + 1) % POSITIONS;
}

void ChainPositions::forget_all()
{
	const qos::SpinLock::HoldKeepingInterrupts hold{lock_};
	for (auto &position : positions_) {
		position = Position{};
	}
	++generation_;
}

bool is_before(const ListPlace &a, const ListPlace &b)
{
	return a.clusters_walked < b.clusters_walked || (a.clusters_walked == b.clusters_walked && a.slot < b.slot);
}

std::uint32_t LookupPlaces::generation() const
{
	const qos::SpinLock::HoldKeepingInterrupts hold{lock_};
	return generation_;
}

bool LookupPlaces::find(const std::uint32_t directory, ListPlace &place) const
{
	const qos::SpinLock::HoldKeepingInterrupts hold{lock_};
	for (const auto &position : positions_) {
		if (position.is_used && position.directory == directory) {
			place = position.place;
			return true;
		}
	}
	return false;
}

void LookupPlaces::remember(const std::uint32_t directory, const ListPlace &place, const std::uint32_t generation)
{
	const qos::SpinLock::HoldKeepingInterrupts hold{lock_};
	if (generation != generation_) {
		return;
	}
	for (auto &position : positions_) {
		if (position.is_used && position.directory == directory) {
			position.place = place;
			return;
		}
	}
	positions_[next_] = Position{true, directory, place};
	next_ = (next_ + 1) % POSITIONS;
}

void LookupPlaces::forget(const std::uint32_t directory)
{
	const qos::SpinLock::HoldKeepingInterrupts hold{lock_};
	for (auto &position : positions_) {
		if (position.is_used && position.directory == directory) {
			position.is_used = false;
		}
	}
	++generation_;	// a lookup begun before this doesn't put it back
}

bool ListPositions::nearest(const std::uint32_t directory, const std::uint32_t index, const std::uint32_t generation,
	std::uint32_t &passed, ListPlace &place) const
{
	bool is_found = false;
	const qos::SpinLock::HoldKeepingInterrupts hold{lock_};
	for (const auto &position : positions_) {
		if (position.is_used && position.directory == directory && position.generation == generation
			&& position.index < index && (!is_found || position.index + 1 > passed)) {
			passed = position.index + 1;
			place = position.place;
			is_found = true;
		}
	}
	return is_found;
}

void ListPositions::remember(const std::uint32_t directory, const std::uint32_t index, const ListPlace &place,
	const std::uint32_t generation)
{
	const qos::SpinLock::HoldKeepingInterrupts hold{lock_};
	// one position per directory (the latest: a listing goes on from where
	// it was), else the next place round
	for (auto &position : positions_) {
		if (position.is_used && position.directory == directory) {
			position = Position{true, directory, index, generation, place};
			return;
		}
	}
	positions_[next_] = Position{true, directory, index, generation, place};
	next_ = (next_ + 1) % POSITIONS;
}

std::uint32_t Lookups::generation() const
{
	const qos::SpinLock::HoldKeepingInterrupts hold{lock_};
	return generation_;
}

bool Lookups::find(const std::string_view path, Found &found) const
{
	if (path.empty() || path.size() > MAX_PATH) {
		return false;
	}
	const qos::SpinLock::HoldKeepingInterrupts hold{lock_};
	for (const auto &entry : entries_) {
		if (entry.path_length == path.size() && std::string_view{entry.path, entry.path_length} == path) {
			memcpy(&found, &entry.found, sizeof(found));
			return true;
		}
	}
	return false;
}

void Lookups::remember(const std::string_view path, const Found &found, const std::uint32_t generation)
{
	if (path.empty() || path.size() > MAX_PATH) {
		return;
	}
	const qos::SpinLock::HoldKeepingInterrupts hold{lock_};
	if (generation != generation_) {
		return;
	}
	Entry *slot = &entries_[next_];
	for (auto &entry : entries_) {
		if (entry.path_length == path.size() && std::string_view{entry.path, entry.path_length} == path) {
			slot = &entry;	// the same path again
			break;
		}
	}
	if (slot == &entries_[next_]) {
		next_ = (next_ + 1) % ENTRIES;
	}
	memcpy(slot->path, path.data(), path.size());
	slot->path_length = path.size();
	memcpy(&slot->found, &found, sizeof(found));
}

void Lookups::update_entry(const std::uint32_t sector, const std::uint32_t offset, const DirEntry &updated,
	const std::uint32_t first_cluster)
{
	const qos::SpinLock::HoldKeepingInterrupts hold{lock_};
	for (auto &entry : entries_) {
		auto &found = entry.found;
		if (entry.path_length != 0 && found.entry_sector == sector && found.entry_offset == offset) {
			found.entry = updated;
			found.cluster = first_cluster;
		}
	}
	++generation_;	// a lookup made before this doesn't put the old size back
}

void Lookups::forget_all()
{
	const qos::SpinLock::HoldKeepingInterrupts hold{lock_};
	for (auto &entry : entries_) {
		entry.path_length = 0;
	}
	++generation_;
}

Lookups::ForgetAtEnd::ForgetAtEnd(Lookups &lookups) : lookups_{lookups}
{
}

Lookups::ForgetAtEnd::~ForgetAtEnd()
{
	lookups_.forget_all();
}

} // namespace fs::fat
