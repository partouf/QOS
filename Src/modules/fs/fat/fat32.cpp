// FAT32: checking a volume and working on it (see fat32.h, Docs/Fat32.md)
#include "fat/fat32.h"
#include "qos/memory.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <new>
#include <string_view>

namespace fs::fat32::detail {

struct Sector {
	alignas(4) std::uint8_t bytes[fat::SECTOR_SIZE];
};

bool has_signature(const std::uint8_t (&sector)[fat::SECTOR_SIZE])
{
	return sector[SIGNATURE_OFFSET] == 0x55 && sector[SIGNATURE_OFFSET + 1] == 0xAA;
}

bool has_jump(const std::uint8_t (&sector)[fat::SECTOR_SIZE])
{
	return (sector[0] == 0xEB && sector[2] == 0x90) || sector[0] == 0xE9;
}

bool is_power_of_two(const std::uint32_t value)
{
	return value != 0 && (value & (value - 1)) == 0;
}

std::uint32_t read_32(const std::uint8_t *at)
{
	std::uint32_t value;
	memcpy(&value, at, sizeof(value));
	return value;
}

void write_32(std::uint8_t *at, const std::uint32_t value)
{
	memcpy(at, &value, sizeof(value));
}

// Walks the 32-byte slots of a directory: always a chain of clusters on
// FAT32, the root's too (with a limit on its length, so a loop ends)
class DirectoryCursor {
public:
	DirectoryCursor(Volume &volume, const std::uint32_t directory)
		: volume_{volume}, layout_{volume.layout_}, cluster_{volume.start_of(directory)} {}

	// The next slot, also a free one (NAME_END, NAME_DELETED), in the
	// cursor's sector (good until the next call); nullptr at the end of the
	// directory, at a broken chain or if the device fails (failed() says
	// which). sector() and offset() say where it is.
	const fat::DirEntry *next_raw()
	{
		const std::uint32_t per_cluster = layout_.sectors_per_cluster * fat::ENTRIES_PER_SECTOR;
		if (slot_ == per_cluster) {	// on to the next cluster
			std::uint32_t next_cluster;
			if (!volume_.next_cluster(cluster_, next_cluster)) {
				failed_ = true;
				return nullptr;
			}
			if (next_cluster >= CLUSTER_END_MIN) {
				return nullptr;
			}
			if (!layout_.is_data_cluster(next_cluster) || ++clusters_walked_ > layout_.cluster_count) {
				failed_ = true;
				return nullptr;
			}
			cluster_ = next_cluster;
			slot_ = 0;
		}
		if (!layout_.is_data_cluster(cluster_)) {
			failed_ = true;
			return nullptr;
		}
		const std::uint32_t sector_number = layout_.first_sector_of(cluster_) + slot_ / fat::ENTRIES_PER_SECTOR;
		if (sector_number != loaded_sector_) {
			if (!volume_.device_->read(sector_number, 1, sector_.bytes)) {
				failed_ = true;
				return nullptr;
			}
			// the sector's bytes are its slots now (no copy of them)
			slots_ = std::start_lifetime_as_array<fat::DirEntry>(static_cast<const void *>(sector_.bytes),
				fat::ENTRIES_PER_SECTOR);
			loaded_sector_ = sector_number;
		}
		const std::uint32_t index = slot_ % fat::ENTRIES_PER_SECTOR;
		offset_ = index * sizeof(fat::DirEntry);
		++slot_;
		return &slots_[index];
	}

	// The next entry fs shows, with its name
	bool next_shown(fat::Found &found)
	{
		const fat::DirEntry *slot;
		while ((slot = next_raw()) != nullptr && slot->name[0] != fat::NAME_END) {
			if (collector_.take(*slot, loaded_sector_, offset_, found)) {
				return true;
			}
		}
		return false;
	}

	// slot (the last next_raw gave, before the end mark) completes an
	// entry fs shows: true, and found filled (as next_shown)
	bool take(const fat::DirEntry &slot, fat::Found &found)
	{
		return collector_.take(slot, loaded_sector_, offset_, found);
	}

	// Where the next slot is; resume(place) goes on from such a place
	fat::ListPlace place() const { return fat::ListPlace{cluster_, slot_, clusters_walked_}; }
	void resume(const fat::ListPlace &place)
	{
		cluster_ = place.cluster;
		slot_ = place.slot;
		clusters_walked_ = place.clusters_walked;
	}

	bool failed() const { return failed_; }
	std::uint32_t sector() const { return loaded_sector_; }	// of the last slot
	std::uint32_t offset() const { return offset_; }
	std::uint32_t cluster() const { return cluster_; }	// the last slot's cluster

private:
	Volume &volume_;
	const Layout &layout_;
	std::uint32_t cluster_;		// the cluster slot_ is in
	std::uint32_t slot_ = 0;	// in cluster_
	std::uint32_t clusters_walked_ = 0;
	std::uint32_t loaded_sector_ = 0xFFFFFFFF;
	std::uint32_t offset_ = 0;	// of the last slot in its sector
	Sector sector_;
	const fat::DirEntry *slots_ = nullptr;	// sector_ as its slots
	fat::EntryCollector collector_{true};	// FAT32: both cluster halves
	bool failed_ = false;
};

} // namespace fs::fat32::detail

namespace fs::fat32 {

fat::Refusal check_boot_sector(const std::uint8_t (&sector)[fat::SECTOR_SIZE], const std::uint32_t first_sector,
	const std::uint32_t available, Layout &layout)
{
	if (!detail::has_signature(sector) || !detail::has_jump(sector)) {
		return fat::Refusal::NO_SIGNATURE;
	}
	BootSector boot;
	memcpy(&boot, sector, sizeof(boot));
	if (boot.bytes_per_sector != fat::SECTOR_SIZE) {
		return fat::Refusal::NOT_512_BYTES;
	}
	// FAT12/16 have a root directory area and a 16-bit FAT size: not ours
	if (boot.root_entries != 0 || boot.fat_sectors_16 != 0) {
		return fat::Refusal::OTHER_KIND;
	}
	const std::uint32_t total = boot.total_sectors_16 != 0 ? boot.total_sectors_16 : boot.total_sectors_32;
	const bool is_media_valid = boot.media == 0xF0 || boot.media >= 0xF8;
	if (!detail::is_power_of_two(boot.sectors_per_cluster) || boot.sectors_per_cluster * fat::SECTOR_SIZE > 32 * 1024
		|| boot.reserved_sectors == 0 || boot.fat_count == 0 || boot.fat_sectors == 0 || boot.version != 0
		|| !is_media_valid) {
		return fat::Refusal::BAD_FIELD;
	}
	Layout result{};
	result.first_sector = first_sector;
	result.sector_count = total;
	result.sectors_per_cluster = boot.sectors_per_cluster;
	result.fat_count = boot.fat_count;
	result.fat_sectors = boot.fat_sectors;
	result.first_fat_sector = first_sector + boot.reserved_sectors;
	result.is_mirrored = (boot.extended_flags & MIRRORING_OFF) == 0;
	result.read_fat = result.is_mirrored ? 0 : boot.extended_flags & ACTIVE_FAT;
	result.root_cluster = boot.root_cluster;
	const std::uint64_t first_data = std::uint64_t{result.first_fat_sector} + std::uint64_t{boot.fat_count} * boot.fat_sectors;
	if (result.read_fat >= boot.fat_count || first_data - first_sector >= total) {
		return fat::Refusal::BAD_FIELD;
	}
	result.first_data_sector = static_cast<std::uint32_t>(first_data);
	result.cluster_count = (total - (result.first_data_sector - first_sector)) / boot.sectors_per_cluster;
	if (result.cluster_count < FAT32_MIN_CLUSTERS) {
		return fat::Refusal::OTHER_KIND;
	}
	// within the 28-bit cluster numbers, the FAT with an entry for every
	// cluster (4 bytes each, from 0), the root a data cluster
	if (result.cluster_count > FAT32_MAX_CLUSTERS
		|| std::uint64_t{boot.fat_sectors} * fat::SECTOR_SIZE < (std::uint64_t{result.cluster_count} + 2) * 4
		|| !result.is_data_cluster(boot.root_cluster)) {
		return fat::Refusal::BAD_FIELD;
	}
	if (total > available) {
		return fat::Refusal::PAST_THE_END;
	}
	const bool has_fs_info = boot.fs_info_sector != 0 && boot.fs_info_sector != 0xFFFF
		&& boot.fs_info_sector < boot.reserved_sectors;
	result.fs_info_sector = has_fs_info ? first_sector + boot.fs_info_sector : 0;
	if (boot.boot_signature == EXTENDED_BOOT_SIGNATURE) {
		result.volume_id = boot.volume_id;
		memcpy(result.label, boot.volume_label, sizeof(result.label));
	} else {
		memcpy(result.label, "NO NAME    ", sizeof(result.label));
	}
	layout = result;
	return fat::Refusal::NONE;
}

fat::Refusal Volume::open(qos::storage::BlockDevice &device, const std::uint32_t first_sector,
	const std::uint32_t sectors)
{
	detail::Sector sector;
	if (device.block_size() != fat::SECTOR_SIZE || !device.read(first_sector, 1, sector.bytes)) {
		return fat::Refusal::NO_SIGNATURE;
	}
	Layout layout{};
	const auto refusal = check_boot_sector(sector.bytes, first_sector, sectors, layout);
	if (refusal != fat::Refusal::NONE) {
		return refusal;
	}
	layout_ = layout;
	memcpy(label_, layout.label, sizeof(label_));
	free_hint_ = fat::FIRST_CLUSTER;
	has_forgotten_free_count_ = false;
	free_count_ = NOT_COUNTED;
	// FSInfo's next free cluster, where the search starts (a hint: checked)
	detail::Sector info;
	if (layout_.fs_info_sector != 0 && device.read(layout_.fs_info_sector, 1, info.bytes)
		&& detail::read_32(info.bytes) == FS_INFO_LEAD_SIGNATURE
		&& detail::read_32(info.bytes + 484) == FS_INFO_SIGNATURE) {
		const auto next_free = detail::read_32(info.bytes + FS_INFO_NEXT_FREE);
		if (layout_.is_data_cluster(next_free)) {
			free_hint_ = next_free;
		}
	} else {
		layout_.fs_info_sector = 0;	// none usable: nothing to keep right
	}
	device_ = &device;
	return fat::Refusal::NONE;
}

std::uint32_t Volume::start_of(const std::uint32_t directory) const
{
	return directory == fat::ROOT ? layout_.root_cluster : directory;
}

bool Volume::entry(const std::uint32_t directory, const std::uint32_t index, fat::Found &found)
{
	if (device_ == nullptr) {
		return false;
	}
	// from where a listing of it got to, if one did (fs::entry is asked
	// for one index after the other)
	const auto generation = lookups_.generation();
	detail::DirectoryCursor cursor{*this, directory};
	std::uint32_t at = 0;
	fat::ListPlace place;
	if (listings_.nearest(directory, index, generation, at, place)) {
		cursor.resume(place);
	}
	for (; at <= index; ++at) {
		if (!cursor.next_shown(found)) {
			return false;
		}
	}
	listings_.remember(directory, index, cursor.place(), generation);
	return true;
}

bool Volume::lookup(const std::string_view path, fat::Found &found, bool &is_root)
{
	is_root = path.empty();
	if (device_ == nullptr || is_root) {
		return device_ != nullptr;
	}
	if (lookups_.find(path, found)) {
		return true;
	}
	const auto generation = lookups_.generation();
	std::uint32_t directory = fat::ROOT;
	std::string_view rest = path;
	while (true) {
		const auto slash = rest.find('/');
		const auto part = rest.substr(0, slash);
		if (part.empty()) {
			return false;	// "a//b", "/a", "a/"
		}
		if (!find_in(directory, part, found)) {
			return false;
		}
		if (slash == std::string_view::npos) {
			lookups_.remember(path, found, generation);
			return true;
		}
		if (!found.is_directory()) {
			return false;
		}
		directory = found.first_cluster();	// 0 for ".." of a directory in the root: the root
		rest = rest.substr(slash + 1);
	}
}

bool Volume::find_in(const std::uint32_t directory, const std::string_view name, fat::Found &found)
{
	// from after where the latest lookup there found its name to the end,
	// then from the start up to there; slot by slot, a name put together
	// only while it can still be the one (fat::NameMatcher)
	const auto generation = lookup_places_.generation();
	fat::ListPlace start;
	const bool has_start = lookup_places_.find(directory, start);
	enum class Outcome : std::uint8_t { FOUND, NOT_THERE, BY_ALIAS, FAILED };
	const auto look = [&](detail::DirectoryCursor &cursor, const fat::ListPlace *until) {
		fat::NameMatcher matcher{name, true};
		const fat::DirEntry *slot;
		while ((until == nullptr || fat::is_before(cursor.place(), *until)) && (slot = cursor.next_raw()) != nullptr
			&& slot->name[0] != fat::NAME_END) {
			switch (matcher.take(*slot, cursor.sector(), cursor.offset(), found)) {
			case fat::NameMatcher::Result::FOUND:
				lookup_places_.remember(directory, cursor.place(), generation);
				return Outcome::FOUND;
			case fat::NameMatcher::Result::BY_ALIAS:
				return Outcome::BY_ALIAS;
			case fat::NameMatcher::Result::NOT_YET:
				break;
			}
		}
		return cursor.failed() ? Outcome::FAILED : Outcome::NOT_THERE;
	};
	detail::DirectoryCursor cursor{*this, directory};
	if (has_start) {
		cursor.resume(start);
	}
	auto outcome = look(cursor, nullptr);
	if (outcome == Outcome::NOT_THERE && has_start) {
		detail::DirectoryCursor from_start{*this, directory};
		outcome = look(from_start, &start);
	}
	if (outcome != Outcome::BY_ALIAS) {
		return outcome == Outcome::FOUND;
	}
	// asked for by the 8.3 name of an entry with a long name: the entry
	// with its long name, put together
	detail::DirectoryCursor whole{*this, directory};
	while (whole.next_shown(found)) {
		if (fat::is_named(found, name)) {
			lookup_places_.remember(directory, whole.place(), generation);
			return true;
		}
	}
	return false;
}

bool Volume::read(const fat::DirEntry &file, const std::uint32_t offset, void *buffer, const std::uint32_t count,
	std::uint32_t &done)
{
	done = 0;
	if (device_ == nullptr) {
		return false;
	}
	if (offset >= file.size || count == 0) {
		return true;
	}
	const std::uint32_t wanted = count < file.size - offset ? count : file.size - offset;
	const std::uint32_t cluster_bytes = layout_.cluster_bytes();
	// to the cluster that holds offset: from the nearest position known
	const std::uint32_t first = static_cast<std::uint32_t>(file.first_cluster_high) << 16 | file.first_cluster;
	const auto generation = positions_.generation();
	std::uint32_t index = offset / cluster_bytes;
	std::uint32_t cluster = 0;
	if (!positions_.follow(first, index, cluster, [this](const std::uint32_t at, std::uint32_t &next) {
		    return layout_.is_data_cluster(at) && next_cluster(at, next);
	    })) {
		return false;
	}
	auto *out = static_cast<std::uint8_t *>(buffer);
	std::uint32_t position = offset;
	while (done < wanted) {
		if (!layout_.is_data_cluster(cluster)) {
			return false;	// ends early, free, bad or out of the volume
		}
		const std::uint32_t in_cluster = position % cluster_bytes;
		std::uint32_t sector = layout_.first_sector_of(cluster) + in_cluster / fat::SECTOR_SIZE;
		std::uint32_t in_sector = in_cluster % fat::SECTOR_SIZE;
		std::uint32_t left_in_cluster = cluster_bytes - in_cluster;
		while (done < wanted && left_in_cluster > 0) {
			const std::uint32_t remaining = wanted - done;
			if (in_sector == 0 && remaining >= fat::SECTOR_SIZE) {
				// whole sectors straight into the caller's buffer
				std::uint32_t sectors = remaining / fat::SECTOR_SIZE;
				if (sectors > left_in_cluster / fat::SECTOR_SIZE) {
					sectors = left_in_cluster / fat::SECTOR_SIZE;
				}
				// and on into the clusters that follow on the disk, in
				// one read (clusters can be as small as a sector)
				while (sectors * fat::SECTOR_SIZE == left_in_cluster && remaining - left_in_cluster >= fat::SECTOR_SIZE) {
					std::uint32_t next;
					if (!next_cluster(cluster, next)) {
						return false;
					}
					if (next != cluster + 1 || !layout_.is_data_cluster(next)) {
						break;
					}
					cluster = next;
					++index;
					left_in_cluster += cluster_bytes;
					sectors = (remaining < left_in_cluster ? remaining : left_in_cluster) / fat::SECTOR_SIZE;
				}
				if (!device_->read(sector, sectors, out + done)) {
					return false;
				}
				done += sectors * fat::SECTOR_SIZE;
				sector += sectors;
				left_in_cluster -= sectors * fat::SECTOR_SIZE;
			} else {
				detail::Sector partial;
				if (!device_->read(sector, 1, partial.bytes)) {
					return false;
				}
				std::uint32_t piece = fat::SECTOR_SIZE - in_sector;
				if (piece > remaining) {
					piece = remaining;
				}
				memcpy(out + done, partial.bytes + in_sector, piece);
				done += piece;
				++sector;
				left_in_cluster -= fat::SECTOR_SIZE - in_sector;
				in_sector = 0;
			}
		}
		position = offset + done;
		if (done < wanted) {
			std::uint32_t next;
			if (!next_cluster(cluster, next)) {
				return false;
			}
			cluster = next;
			++index;
		}
	}
	positions_.remember(first, index, cluster, generation);	// the next read goes on from here
	return true;
}

bool Volume::write(const std::string_view path, const std::uint32_t offset, const void *data, const std::uint32_t count,
	std::uint32_t &done)
{
	done = 0;
	if (device_ == nullptr) {
		return false;
	}
	const qos::SpinLock::HoldKeepingInterrupts hold{write_lock_};
	fat::Found file;
	bool is_root = false;
	if (!lookup(path, file, is_root) || is_root || file.is_directory() || offset > file.entry.size) {
		return false;
	}
	if (count == 0) {
		return true;
	}
	const std::uint32_t cluster_bytes = layout_.cluster_bytes();
	const auto *in = static_cast<const std::uint8_t *>(data);
	std::uint32_t first = file.first_cluster();
	// to the cluster that holds offset: previous is the one before it (0:
	// none), current 0 if the chain ends there (offset at its end)
	// (the one before from the nearest position known)
	const auto generation = positions_.generation();
	std::uint32_t index = offset / cluster_bytes;
	std::uint32_t previous = 0;
	std::uint32_t current = first;
	if (index > 0) {
		std::uint32_t next;
		if (!positions_.follow(first, index - 1, previous, [this](const std::uint32_t at, std::uint32_t &following) {
			    return layout_.is_data_cluster(at) && next_cluster(at, following);
		    }) || !layout_.is_data_cluster(previous) || !next_cluster(previous, next)) {
			return false;	// shorter than the size says
		}
		current = next >= CLUSTER_END_MIN ? 0 : next;
	}
	bool ok = true;
	std::uint32_t in_cluster = offset % cluster_bytes;
	while (done < count) {
		std::uint32_t piece = cluster_bytes - in_cluster;
		if (piece > count - done) {
			piece = count - done;
		}
		if (current == 0) {
			// new clusters, as many as the rest needs, a run of free ones one
			// after another at a time: its data first (in one write), then
			// it is a chain that ends, then the one before (or the directory
			// entry, at the end) points to it
			const std::uint32_t wanted = (in_cluster + (count - done) + cluster_bytes - 1) / cluster_bytes;
			std::uint32_t fresh;
			std::uint32_t length;
			if (!find_free_run(wanted, fresh, length)) {
				break;	// full: what fits
			}
			const std::uint32_t bytes = std::min(count - done, length * cluster_bytes - in_cluster);
			if (!write_in_clusters(fresh, in_cluster, in + done, bytes) || !link_run(fresh, length)
				|| (previous != 0 && !set_cluster(previous, fresh))) {
				ok = false;
				break;
			}
			if (previous == 0) {
				first = fresh;
			}
			done += bytes;
			in_cluster = 0;
			index += length;	// the cluster after the run: none yet
			previous = fresh + length - 1;
			continue;
		} else if (!layout_.is_data_cluster(current) || !write_in_clusters(current, in_cluster, in + done, piece)) {
			ok = false;
			break;
		}
		done += piece;
		in_cluster = 0;
		if (done < count) {
			std::uint32_t next;
			if (!next_cluster(current, next)) {
				ok = false;
				break;
			}
			previous = current;
			current = next >= CLUSTER_END_MIN ? 0 : next;
			++index;
		}
	}
	if (current != 0) {
		positions_.remember(first, index, current, generation);	// the next write goes on from here
	} else if (previous != 0 && index > 0) {
		positions_.remember(first, index - 1, previous, generation);	// it ended in clusters it added
	}
	// the size last; also after a failure, for what was written and linked
	const std::uint32_t end = offset + done;
	// the size and first cluster if they changed, and when it was written whenever something was
	if (done > 0 || end > file.entry.size || first != file.first_cluster()) {
		ok = update_entry(file, end > file.entry.size ? end : file.entry.size, first) && ok;
	}
	return ok;
}

bool Volume::create(const std::string_view path)
{
	if (device_ == nullptr) {
		return false;
	}
	std::string_view parent;
	std::string_view name;
	fat::split_path(path, parent, name);
	fat::DirEntry entry{};
	entry.attributes = fat::ATTR_ARCHIVE;
	fat::stamp_made(entry);
	const qos::SpinLock::HoldKeepingInterrupts hold{write_lock_};
	fat::Found made;
	{
		const fat::Lookups::ForgetAtEnd forget{lookups_};	// a directory changes
		std::uint32_t directory = fat::ROOT;
		// refused if there is something by that name (long or 8.3)
		if (name.empty() || !directory_at(parent, directory) || !place(directory, name, false, entry, true, &made)) {
			return false;
		}
	}
	// what usually comes next (a status, a write) finds it without a scan
	lookups_.remember(path, made, lookups_.generation());
	return true;
}

bool Volume::make_directory(const std::string_view path)
{
	if (device_ == nullptr) {
		return false;
	}
	std::string_view parent;
	std::string_view name;
	fat::split_path(path, parent, name);
	const qos::SpinLock::HoldKeepingInterrupts hold{write_lock_};
	const fat::Lookups::ForgetAtEnd forget{lookups_};	// a directory changes
	fat::Found found;
	bool is_root = false;
	std::uint32_t directory = fat::ROOT;
	std::uint32_t fresh = 0;
	// (taken names refused before anything is written)
	if (name.empty() || lookup(path, found, is_root) || !directory_at(parent, directory) || !find_free_cluster(fresh)) {
		return false;
	}
	// its cluster ("." and "..", then zeros) and the FAT first, its entry
	// last: cut short, at most a cluster stays taken that no entry owns
	detail::Sector sector;
	fat::new_directory_start(fresh, directory, sector.bytes);
	for (std::uint32_t i = 0; i < layout_.sectors_per_cluster; ++i) {
		if (!device_->write(layout_.first_sector_of(fresh) + i, 1, sector.bytes)) {
			return false;
		}
		memset(sector.bytes, 0, sizeof(sector.bytes));
	}
	if (!set_cluster(fresh, CLUSTER_END)) {
		return false;
	}
	if (!place(directory, name, false, fat::new_directory_entry(fresh), false)) {
		static_cast<void>(free_chain(fresh));	// no entry: its cluster is free again
		return false;
	}
	return true;
}

bool Volume::remove(const std::string_view path)
{
	if (device_ == nullptr) {
		return false;
	}
	const qos::SpinLock::HoldKeepingInterrupts hold{write_lock_};
	const fat::Lookups::ForgetAtEnd forget{lookups_};	// a directory changes
	fat::Found file;
	bool is_root = false;
	// a directory only when empty, as rmdir
	if (!lookup(path, file, is_root) || is_root || (file.is_directory() && !is_empty(file.first_cluster()))) {
		return false;
	}
	if (file.is_directory()) {
		lookup_places_.forget(file.first_cluster());	// its cluster may name another directory later
	}
	// the entry and its long name's parts first, then its clusters: cut
	// short, at most clusters stay taken that no file owns
	return delete_entry(file) && free_chain(file.first_cluster());
}

bool Volume::is_empty(const std::uint32_t directory)
{
	detail::DirectoryCursor cursor{*this, directory};
	fat::Found found;
	return !cursor.next_shown(found) && !cursor.failed();
}

bool Volume::delete_entry(const fat::Found &file, const bool keep_entry)
{
	if (!keep_entry) {
		fat::DirEntry deleted = file.entry;
		deleted.name[0] = fat::NAME_DELETED;
		if (!write_slot(file.entry_sector, file.entry_offset, &deleted)) {
			return false;
		}
	}
	for (std::uint32_t i = 0; i < file.part_count; ++i) {
		if (!mark_deleted(file.part_sectors[i], file.part_offsets[i])) {
			return false;
		}
	}
	return true;
}

bool Volume::free_chain(std::uint32_t cluster)
{
	// these clusters may start or continue another chain later: whatever
	// way this returns, no position into them is kept
	struct ForgetPositions {
		fat::ChainPositions &positions;
		~ForgetPositions() { positions.forget_all(); }
	} const forget{positions_};
	for (std::uint32_t freed = 0; layout_.is_data_cluster(cluster) && freed < layout_.cluster_count; ++freed) {
		std::uint32_t next;
		if (!next_cluster(cluster, next) || !set_cluster(cluster, CLUSTER_FREE)) {
			return false;
		}
		if (cluster < free_hint_) {
			free_hint_ = cluster;
		}
		cluster = next;
	}
	return true;
}

bool Volume::rename(const std::string_view from, const std::string_view to)
{
	if (device_ == nullptr) {
		return false;
	}
	std::string_view parent;
	std::string_view name;
	fat::split_path(to, parent, name);
	const qos::SpinLock::HoldKeepingInterrupts hold{write_lock_};
	const fat::Lookups::ForgetAtEnd forget{lookups_};	// a directory changes
	fat::Found file;
	bool is_root = false;
	std::uint32_t directory = fat::ROOT;
	std::string_view old_parent;
	std::string_view old_name;
	fat::split_path(from, old_parent, old_name);
	std::uint32_t old_directory = fat::ROOT;
	if (!lookup(from, file, is_root) || is_root || !directory_at(parent, directory)
		|| !directory_at(old_parent, old_directory)) {
		return false;
	}
	// a directory moves with what is in it: only its entry and its ".."
	// change; not into itself or anything inside it
	const bool is_directory = file.is_directory();
	if (is_directory && is_within(directory, file.first_cluster())) {
		return false;
	}
	// what is there by the new name (not this one, by another name or case)
	// is replaced: a file by a file, an empty directory by a directory. The
	// new entry first, then the replaced one deleted (its clusters freed),
	// then the old one with its long name. A file keeps its executable mark.
	fat::Found replaced;
	const bool has_replaced = lookup(to, replaced, is_root) && !is_root
		&& !(replaced.entry_sector == file.entry_sector && replaced.entry_offset == file.entry_offset);
	if (has_replaced && (replaced.is_directory() != is_directory
			|| (is_directory && !is_empty(replaced.first_cluster())))) {
		return false;
	}
	if (!place(directory, name, fat::is_executable(file.entry), file.entry, false)) {
		return false;
	}
	if (is_directory && directory != old_directory && !set_parent(file.first_cluster(), directory)) {
		return false;
	}
	if (has_replaced && !(delete_entry(replaced) && free_chain(replaced.first_cluster()))) {
		return false;
	}
	return delete_entry(file);
}

bool Volume::parent_of(const std::uint32_t directory, std::uint32_t &parent)
{
	if (directory == fat::ROOT) {
		return false;
	}
	detail::Sector work;
	if (!device_->read(layout_.first_sector_of(directory), 1, work.bytes)) {
		return false;
	}
	fat::DirEntry dots;
	memcpy(&dots, work.bytes + sizeof(fat::DirEntry), sizeof(dots));	// the second slot: ".."
	if (memcmp(dots.name, "..         ", 11) != 0) {
		return false;
	}
	parent = static_cast<std::uint32_t>(dots.first_cluster_high) << 16 | dots.first_cluster;
	return true;
}

bool Volume::set_parent(const std::uint32_t directory, const std::uint32_t parent)
{
	detail::Sector work;
	const auto sector = layout_.first_sector_of(directory);
	if (!device_->read(sector, 1, work.bytes)) {
		return false;
	}
	fat::DirEntry dots;
	memcpy(&dots, work.bytes + sizeof(fat::DirEntry), sizeof(dots));
	if (memcmp(dots.name, "..         ", 11) != 0) {
		return false;
	}
	dots.first_cluster = static_cast<std::uint16_t>(parent);
	dots.first_cluster_high = static_cast<std::uint16_t>(parent >> 16);
	memcpy(work.bytes + sizeof(fat::DirEntry), &dots, sizeof(dots));
	return device_->write(sector, 1, work.bytes);
}

bool Volume::is_within(std::uint32_t directory, const std::uint32_t moved)
{
	for (std::uint32_t steps = 0; directory != fat::ROOT; ++steps) {
		if (directory == moved || steps > layout_.cluster_count) {
			return true;
		}
		if (!parent_of(directory, directory)) {
			return true;
		}
	}
	return false;
}

bool Volume::set_flags(const std::string_view path, const bool executable, const bool module)
{
	if (device_ == nullptr) {
		return false;
	}
	std::string_view parent;
	std::string_view name;
	fat::split_path(path, parent, name);
	const qos::SpinLock::HoldKeepingInterrupts hold{write_lock_};
	const fat::Lookups::ForgetAtEnd forget{lookups_};	// a directory changes
	fat::Found file;
	bool is_root = false;
	std::uint32_t directory = fat::ROOT;
	if (!lookup(path, file, is_root) || is_root || file.is_directory() || !directory_at(parent, directory)) {
		return false;
	}
	if (fat::is_module(file.entry) != module) {	// the attribute in place
		fat::DirEntry changed = file.entry;
		changed.attributes = static_cast<std::uint8_t>(module ? changed.attributes | fat::ATTR_SYSTEM
			: changed.attributes & ~fat::ATTR_SYSTEM);
		if (!write_slot(file.entry_sector, file.entry_offset, &changed)) {
			return false;
		}
		file.entry = changed;
	}
	if (fat::is_executable(file.entry) == executable) {
		return true;
	}
	// the name it shows stays (its long name, or its 8.3 name as a long
	// one); a new entry with the right alias, then the old one deleted
	return place(directory, file.name_view(), executable, file.entry, false) && delete_entry(file);
}

bool Volume::truncate(const std::string_view path, const std::uint32_t size)
{
	if (device_ == nullptr) {
		return false;
	}
	const qos::SpinLock::HoldKeepingInterrupts hold{write_lock_};
	const fat::Lookups::ForgetAtEnd forget{lookups_};	// a directory changes
	fat::Found file;
	bool is_root = false;
	if (!lookup(path, file, is_root) || is_root || file.is_directory() || size > file.entry.size) {
		return false;
	}
	if (size == file.entry.size) {
		return true;
	}
	const std::uint32_t kept = (size + layout_.cluster_bytes() - 1) / layout_.cluster_bytes();
	const std::uint32_t first = file.first_cluster();
	if (kept == 0) {	// no clusters: the entry first, then the chain freed
		return update_entry(file, 0, 0) && free_chain(first);
	}
	std::uint32_t last = first;	// the last cluster kept
	for (std::uint32_t i = 1; i < kept; ++i) {
		std::uint32_t next;
		if (!next_cluster(last, next) || !layout_.is_data_cluster(next)) {
			return false;
		}
		last = next;
	}
	std::uint32_t rest;
	if (!update_entry(file, size, static_cast<std::uint32_t>(first)) || !next_cluster(last, rest)) {
		return false;
	}
	return set_cluster(last, CLUSTER_END) && (!layout_.is_data_cluster(rest) || free_chain(rest));
}

bool Volume::directory_at(const std::string_view parent, std::uint32_t &directory)
{
	directory = fat::ROOT;
	if (parent.empty()) {
		return true;
	}
	fat::Found found;
	bool is_root = false;
	if (!lookup(parent, found, is_root) || (!is_root && !found.is_directory())) {
		return false;
	}
	directory = is_root ? fat::ROOT : found.first_cluster();
	return true;
}

bool Volume::place(const std::uint32_t directory, const std::string_view name, const bool executable, fat::DirEntry entry,
	const bool must_be_new, fat::Found *made)
{
	// a new entry may lie across where a lookup there got to: forgotten
	// before it is written and after (a lookup meanwhile)
	struct ForgetPlaces {
		fat::LookupPlaces &places;
		std::uint32_t directory;
		~ForgetPlaces() { places.forget(directory); }
	} const forget{lookup_places_, directory};
	lookup_places_.forget(directory);
	std::uint8_t case_flags = 0;
	const bool is_short = !executable && fat::make_short_name(name, entry.name, case_flags) && !fat::is_executable(entry);
	const std::uint32_t parts = is_short ? 0 : fat::long_name_part_count(name);
	if (!is_short && (!fat::is_valid_long_name(name) || parts > fat::LONG_NAME_PARTS)) {
		return false;
	}
	// one pass over the directory for all of it: a pass for each (and one
	// per alias number tried) made creating files in a directory of many
	// ever slower
	Survey survey;
	if (!survey_directory(directory, parts + 1, must_be_new ? name : std::string_view{}, !is_short, survey)
		|| survey.is_name_taken) {
		return false;
	}
	if (is_short) {
		entry.case_flags = case_flags;
	} else {
		for (std::uint32_t number = 1;; ++number) {
			if (number > MAX_ALIAS_NUMBER) {
				return false;
			}
			fat::make_alias(name, number, executable, fat::is_executable(entry) ? entry.name[10] : ' ', entry.name);
			fat::ShortName alias;
			std::ranges::copy(entry.name, alias.begin());
			if (!std::ranges::binary_search(survey.short_names, alias)) {
				break;
			}
		}
		entry.case_flags = 0;
	}
	if (survey.run < parts + 1 && !grow(directory, parts + 1, survey)) {
		return false;
	}
	const std::uint8_t checksum = fat::short_name_checksum(entry.name);
	for (std::uint32_t i = 0; i < parts; ++i) {	// the last part first
		const auto part = fat::long_name_part(name, parts - i, parts, checksum);
		if (!write_slot(survey.slots[i].sector, survey.slots[i].offset, &part)) {
			return false;
		}
	}
	if (!write_slot(survey.slots[parts].sector, survey.slots[parts].offset, &entry)) {
		return false;
	}
	if (made != nullptr) {	// as a lookup would find it (the name it shows is name)
		*made = fat::Found{};
		made->entry = entry;
		memcpy(made->name, name.data(), name.size());
		made->name_length = name.size();
		made->cluster = static_cast<std::uint32_t>(entry.first_cluster_high) << 16 | entry.first_cluster;
		made->entry_sector = survey.slots[parts].sector;
		made->entry_offset = survey.slots[parts].offset;
		made->part_count = parts;
		for (std::uint32_t i = 0; i < parts; ++i) {
			made->part_sectors[i] = survey.slots[i].sector;
			made->part_offsets[i] = static_cast<std::uint16_t>(survey.slots[i].offset);
		}
	}
	return true;
}

bool Volume::survey_directory(const std::uint32_t directory, const std::uint32_t count, const std::string_view name,
	const bool with_short_names, Survey &survey)
{
	detail::DirectoryCursor cursor{*this, directory};
	const fat::DirEntry *slot;
	fat::Found found;
	bool is_past_end = false;
	// past the end mark only as far as the run of free slots needs
	while ((!is_past_end || survey.run < count) && (slot = cursor.next_raw()) != nullptr) {
		is_past_end = is_past_end || slot->name[0] == fat::NAME_END;
		if (survey.run < count) {	// the first run long enough
			if (is_past_end || slot->name[0] == fat::NAME_DELETED) {
				survey.slots[survey.run++] = Slot{cursor.sector(), cursor.offset()};
			} else {
				survey.run = 0;
			}
		}
		if (is_past_end) {
			continue;
		}
		if (with_short_names && slot->name[0] != fat::NAME_DELETED
			&& (slot->attributes & fat::ATTR_LONG_NAME_MASK) != fat::ATTR_LONG_NAME) {
			fat::ShortName short_name;
			std::ranges::copy(slot->name, short_name.begin());
			survey.short_names.push_back(short_name);
		}
		if (!name.empty() && cursor.take(*slot, found) && fat::is_named(found, name)) {
			survey.is_name_taken = true;
			return true;
		}
	}
	survey.last_cluster = cursor.cluster();
	std::ranges::sort(survey.short_names);
	return !cursor.failed();
}

bool Volume::grow(const std::uint32_t directory, const std::uint32_t count, Survey &survey)
{
	// clusters of zeros (free slots) at its end, the run going on into
	// them
	std::uint32_t last = survey.last_cluster;
	while (survey.run < count) {
		std::uint32_t fresh;
		if (!find_free_cluster(fresh)) {
			return false;
		}
		detail::Sector zeros{};
		for (std::uint32_t i = 0; i < layout_.sectors_per_cluster; ++i) {
			if (!device_->write(layout_.first_sector_of(fresh) + i, 1, zeros.bytes)) {
				return false;
			}
		}
		if (!set_cluster(fresh, CLUSTER_END) || !set_cluster(last, fresh)) {
			return false;
		}
		last = fresh;
		for (std::uint32_t i = 0; i < layout_.sectors_per_cluster * fat::ENTRIES_PER_SECTOR && survey.run < count; ++i) {
			survey.slots[survey.run++] = Slot{layout_.first_sector_of(fresh) + i / fat::ENTRIES_PER_SECTOR,
				static_cast<std::uint32_t>((i % fat::ENTRIES_PER_SECTOR) * sizeof(fat::DirEntry))};
		}
	}
	return true;
}

bool Volume::write_slot(const std::uint32_t sector, const std::uint32_t offset, const void *slot)
{
	detail::Sector work;
	if (!device_->read(sector, 1, work.bytes)) {
		return false;
	}
	memcpy(work.bytes + offset, slot, sizeof(fat::DirEntry));
	return device_->write(sector, 1, work.bytes);
}

bool Volume::mark_deleted(const std::uint32_t sector, const std::uint32_t offset)
{
	detail::Sector work;
	if (!device_->read(sector, 1, work.bytes)) {
		return false;
	}
	work.bytes[offset] = static_cast<std::uint8_t>(fat::NAME_DELETED);
	return device_->write(sector, 1, work.bytes);
}

bool Volume::forget_free_count()
{
	if (has_forgotten_free_count_ || layout_.fs_info_sector == 0) {
		has_forgotten_free_count_ = true;
		return true;
	}
	detail::Sector info;
	if (!device_->read(layout_.fs_info_sector, 1, info.bytes)) {
		return false;
	}
	detail::write_32(info.bytes + FS_INFO_FREE_COUNT, FS_INFO_UNKNOWN);
	if (!device_->write(layout_.fs_info_sector, 1, info.bytes)) {
		return false;
	}
	has_forgotten_free_count_ = true;
	return true;
}

bool Volume::set_cluster(const std::uint32_t cluster, const std::uint32_t value)
{
	if (!forget_free_count()) {
		return false;
	}
	const std::uint32_t in_sector = cluster * 4 % fat::SECTOR_SIZE;
	for (std::uint32_t copy = 0; copy < layout_.fat_count; ++copy) {
		if (!layout_.is_mirrored && copy != layout_.read_fat) {
			continue;	// without mirroring only the active FAT counts
		}
		const std::uint32_t sector = layout_.fat_sector_of(copy, cluster);
		detail::Sector work;
		if (!device_->read(sector, 1, work.bytes)) {
			return false;
		}
		const auto old = detail::read_32(work.bytes + in_sector);
		detail::write_32(work.bytes + in_sector, (old & ~ENTRY_MASK) | (value & ENTRY_MASK));
		if (!device_->write(sector, 1, work.bytes)) {
			free_count_ = NOT_COUNTED;
			return false;
		}
		if (copy == layout_.read_fat && free_count_ != NOT_COUNTED) {
			const bool was_free = (old & ENTRY_MASK) == CLUSTER_FREE;
			const bool is_free = (value & ENTRY_MASK) == CLUSTER_FREE;
			free_count_ = free_count_ - (was_free ? 1 : 0) + (is_free ? 1 : 0);
		}
	}
	return true;
}

bool Volume::free_clusters(std::uint32_t &count)
{
	const qos::SpinLock::HoldKeepingInterrupts hold{write_lock_};
	if (free_count_ == NOT_COUNTED && !count_free_clusters(free_count_)) {
		free_count_ = NOT_COUNTED;
		return false;
	}
	count = free_count_;
	return true;
}

bool Volume::count_free_clusters(std::uint32_t &count)
{
	// 32KB at a time: a big partition's FAT is tens of megabytes, and each
	// read is a disk command
	constexpr std::uint32_t PIECE_SECTORS = 64;
	constexpr std::uint32_t PER_SECTOR = fat::SECTOR_SIZE / 4;
	const std::unique_ptr<std::uint32_t[]> entries{new (std::nothrow) std::uint32_t[PIECE_SECTORS * PER_SECTOR]};
	if (!entries) {
		return false;
	}
	const std::uint32_t first = layout_.fat_sector_of(layout_.read_fat, 0);
	const std::uint32_t end = layout_.last_cluster() + 1;
	const std::uint32_t sectors = (end + PER_SECTOR - 1) / PER_SECTOR;
	count = 0;
	for (std::uint32_t done = 0; done < sectors; done += PIECE_SECTORS) {
		const std::uint32_t piece = std::min(PIECE_SECTORS, sectors - done);
		if (!device_->read(first + done, piece, entries.get())) {
			return false;
		}
		const std::uint32_t base = done * PER_SECTOR;	// entries[0]'s cluster
		const std::uint32_t from = base < fat::FIRST_CLUSTER ? fat::FIRST_CLUSTER : base;
		const std::uint32_t to = std::min(end, base + piece * PER_SECTOR);
		for (std::uint32_t cluster = from; cluster < to; ++cluster) {
			count += (entries[cluster - base] & ENTRY_MASK) == CLUSTER_FREE ? 1 : 0;
		}
	}
	return true;
}

bool Volume::find_free_cluster(std::uint32_t &cluster)
{
	constexpr std::uint32_t PER_SECTOR = fat::SECTOR_SIZE / 4;
	const std::uint32_t clusters = layout_.cluster_count;
	std::uint32_t candidate = layout_.is_data_cluster(free_hint_) ? free_hint_ : fat::FIRST_CLUSTER;
	detail::Sector work;
	std::uint32_t loaded = 0xFFFFFFFF;
	for (std::uint32_t tried = 0; tried < clusters; ++tried) {
		const std::uint32_t sector = layout_.fat_sector_of(layout_.read_fat, candidate);
		if (sector != loaded) {
			if (!device_->read(sector, 1, work.bytes)) {
				return false;
			}
			loaded = sector;
		}
		if ((detail::read_32(work.bytes + (candidate % PER_SECTOR) * 4) & ENTRY_MASK) == CLUSTER_FREE) {
			cluster = candidate;
			free_hint_ = candidate + 1;	// this one is taken next (set_cluster)
			return true;
		}
		candidate = candidate == layout_.last_cluster() ? fat::FIRST_CLUSTER : candidate + 1;
	}
	return false;
}

bool Volume::find_free_run(const std::uint32_t wanted, std::uint32_t &first, std::uint32_t &length)
{
	constexpr std::uint32_t PER_SECTOR = fat::SECTOR_SIZE / 4;
	if (!find_free_cluster(first)) {
		return false;
	}
	length = 1;
	detail::Sector work;
	std::uint32_t loaded = 0xFFFFFFFF;
	while (length < wanted && first + length <= layout_.last_cluster()) {
		const std::uint32_t candidate = first + length;
		const std::uint32_t sector = layout_.fat_sector_of(layout_.read_fat, candidate);
		if (sector != loaded) {
			if (!device_->read(sector, 1, work.bytes)) {
				return false;
			}
			loaded = sector;
		}
		if ((detail::read_32(work.bytes + (candidate % PER_SECTOR) * 4) & ENTRY_MASK) != CLUSTER_FREE) {
			break;
		}
		++length;
	}
	free_hint_ = first + length;	// these are taken next (link_run)
	return true;
}

bool Volume::link_run(const std::uint32_t first, const std::uint32_t length)
{
	constexpr std::uint32_t PER_SECTOR = fat::SECTOR_SIZE / 4;
	if (!forget_free_count()) {
		return false;
	}
	const std::uint32_t end = first + length;
	for (std::uint32_t copy = 0; copy < layout_.fat_count; ++copy) {
		if (!layout_.is_mirrored && copy != layout_.read_fat) {
			continue;	// without mirroring only the active FAT counts
		}
		for (std::uint32_t cluster = first; cluster < end;) {
			const std::uint32_t sector = layout_.fat_sector_of(copy, cluster);
			const std::uint32_t in_sector_end = std::min(end, (cluster / PER_SECTOR + 1) * PER_SECTOR);
			detail::Sector work;
			if (!device_->read(sector, 1, work.bytes)) {
				return false;
			}
			for (; cluster < in_sector_end; ++cluster) {
				auto *const entry = work.bytes + (cluster % PER_SECTOR) * 4;
				const std::uint32_t value = cluster + 1 == end ? CLUSTER_END : cluster + 1;
				detail::write_32(entry, (detail::read_32(entry) & ~ENTRY_MASK) | (value & ENTRY_MASK));
			}
			if (!device_->write(sector, 1, work.bytes)) {
				free_count_ = NOT_COUNTED;
				return false;
			}
		}
	}
	if (free_count_ != NOT_COUNTED) {
		free_count_ -= length;	// all were free (find_free_run)
	}
	return true;
}

bool Volume::write_in_clusters(const std::uint32_t cluster, const std::uint32_t in_cluster, const std::uint8_t *data,
	const std::uint32_t count)
{
	std::uint32_t sector = layout_.first_sector_of(cluster) + in_cluster / fat::SECTOR_SIZE;
	std::uint32_t in_sector = in_cluster % fat::SECTOR_SIZE;
	std::uint32_t written = 0;
	while (written < count) {
		const std::uint32_t remaining = count - written;
		if (in_sector == 0 && remaining >= fat::SECTOR_SIZE) {
			const std::uint32_t sectors = remaining / fat::SECTOR_SIZE;	// within the clusters: count fits them
			if (!device_->write(sector, sectors, data + written)) {
				return false;
			}
			written += sectors * fat::SECTOR_SIZE;
			sector += sectors;
		} else {
			detail::Sector work;
			if (!device_->read(sector, 1, work.bytes)) {
				return false;
			}
			std::uint32_t piece = fat::SECTOR_SIZE - in_sector;
			if (piece > remaining) {
				piece = remaining;
			}
			memcpy(work.bytes + in_sector, data + written, piece);
			if (!device_->write(sector, 1, work.bytes)) {
				return false;
			}
			written += piece;
			++sector;
			in_sector = 0;
		}
	}
	return true;
}

bool Volume::update_entry(const fat::Found &file, const std::uint32_t size, const std::uint32_t first_cluster)
{
	detail::Sector work;
	if (!device_->read(file.entry_sector, 1, work.bytes)) {
		return false;
	}
	fat::DirEntry entry;
	memcpy(&entry, work.bytes + file.entry_offset, sizeof(entry));
	entry.size = size;
	entry.first_cluster = static_cast<std::uint16_t>(first_cluster);
	entry.first_cluster_high = static_cast<std::uint16_t>(first_cluster >> 16);
	fat::stamp_written(entry);
	memcpy(work.bytes + file.entry_offset, &entry, sizeof(entry));
	const bool written = device_->write(file.entry_sector, 1, work.bytes);
	lookups_.update_entry(file.entry_sector, file.entry_offset, entry, first_cluster);
	return written;
}

bool Volume::next_cluster(const std::uint32_t cluster, std::uint32_t &next)
{
	if (device_ == nullptr || cluster > layout_.last_cluster()) {
		return false;
	}
	detail::Sector sector;
	if (!device_->read(layout_.fat_sector_of(layout_.read_fat, cluster), 1, sector.bytes)) {
		return false;
	}
	next = detail::read_32(sector.bytes + cluster * 4 % fat::SECTOR_SIZE) & ENTRY_MASK;
	return true;
}

} // namespace fs::fat32
