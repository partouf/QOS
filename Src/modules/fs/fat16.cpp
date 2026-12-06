// FAT16: finding and checking a volume (see fat16.h, Docs/Fat16.md)
#include "fat16.h"
#include "qos/memory.h"

#include <cstdint>
#include <string_view>

// Internal to this file
namespace fs::fat16::detail {

struct Sector {
	alignas(4) std::uint8_t bytes[SECTOR_SIZE];
};

bool has_signature(const std::uint8_t (&sector)[SECTOR_SIZE])
{
	return sector[SIGNATURE_OFFSET] == 0x55 && sector[SIGNATURE_OFFSET + 1] == 0xAA;
}

bool has_jump(const std::uint8_t (&sector)[SECTOR_SIZE])
{
	return (sector[0] == 0xEB && sector[2] == 0x90) || sector[0] == 0xE9;
}

bool is_power_of_two(const std::uint32_t value)
{
	return value != 0 && (value & (value - 1)) == 0;
}

bool is_fat16_partition(const std::uint8_t type)
{
	return type == PARTITION_FAT16_SMALL || type == PARTITION_FAT16 || type == PARTITION_FAT16_LBA;
}

char to_lower(const char c)
{
	return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

bool equal_ignoring_case(const std::string_view a, const std::string_view b)
{
	if (a.size() != b.size()) {
		return false;
	}
	for (std::uint32_t i = 0; i < a.size(); ++i) {
		if (to_lower(a[i]) != to_lower(b[i])) {
			return false;
		}
	}
	return true;
}

// The 8.3 name as "name.ext" into found (no dot without an extension)
void put_short_name(const DirEntry &entry, Found &found)
{
	std::uint32_t length = 0;
	const auto put_part = [&](const std::uint32_t from, const std::uint32_t size, const bool lower) {
		std::uint32_t end = from + size;
		while (end > from && entry.name[end - 1] == ' ') {
			--end;
		}
		for (std::uint32_t i = from; i < end; ++i) {
			char c = entry.name[i];
			if (i == 0 && c == NAME_KANJI_E5) {
				c = static_cast<char>(0xE5);
			}
			if (static_cast<std::uint8_t>(c) >= 0x80) {
				c = '?';
			}
			found.name[length++] = lower ? to_lower(c) : c;
		}
		return end > from;
	};
	put_part(0, 8, (entry.case_flags & LOWER_CASE_NAME) != 0);
	if (entry.name[8] != ' ') {
		found.name[length++] = '.';
		put_part(8, 3, (entry.case_flags & LOWER_CASE_EXTENSION) != 0);
	}
	found.name_length = length;
}

// A long name being put together from its parts, the last part first
class LongName {
public:
	void reset() { expected_ = 0; }

	// One part; a part out of order starts over (or drops the name)
	void add(const LongNameEntry &part)
	{
		const std::uint32_t order = part.order & LONG_NAME_ORDER_MASK;
		if ((part.order & LONG_NAME_LAST) != 0) {
			if (order == 0 || order * LONG_NAME_CHARACTERS > LONG_NAME_MAX + LONG_NAME_CHARACTERS - 1) {
				expected_ = 0;
				return;
			}
			checksum_ = part.checksum;
			length_ = order * LONG_NAME_CHARACTERS;	// shortened at the 0x0000
			expected_ = order;
		} else if (expected_ == 0 || order != expected_ || part.checksum != checksum_) {
			expected_ = 0;
			return;
		}
		const std::uint8_t *pieces[3] = {part.name1, part.name2, part.name3};
		constexpr std::uint32_t COUNTS[3] = {sizeof(part.name1) / 2, sizeof(part.name2) / 2, sizeof(part.name3) / 2};
		std::uint32_t at = (order - 1) * LONG_NAME_CHARACTERS;
		for (std::uint32_t piece = 0; piece < 3; ++piece) {
			for (std::uint32_t i = 0; i < COUNTS[piece]; ++i, ++at) {
				const auto character = static_cast<std::uint16_t>(pieces[piece][2 * i] | (pieces[piece][2 * i + 1] << 8));
				if (character == 0x0000 && at < length_) {
					length_ = at;
				}
				if (at < length_ && at < LONG_NAME_MAX) {
					text_[at] = character >= 0x20 && character < 0x7F ? static_cast<char>(character) : '?';
				}
			}
		}
		--expected_;
		complete_ = expected_ == 0;
		if (!complete_) {
			return;
		}
		expected_ = 0;
	}

	// The name, if the parts were complete and belong to entry
	bool take(const DirEntry &entry, Found &found)
	{
		const bool belongs = complete_ && length_ > 0 && length_ <= LONG_NAME_MAX
			&& checksum_ == short_name_checksum(entry.name);
		complete_ = false;
		expected_ = 0;
		if (!belongs) {
			return false;
		}
		memcpy(found.name, text_, length_);
		found.name_length = length_;
		return true;
	}

private:
	char text_[LONG_NAME_MAX];
	std::uint32_t length_ = 0;
	std::uint32_t expected_ = 0;	// the order of the next part; 0: none expected
	std::uint8_t checksum_ = 0;
	bool complete_ = false;
};

// Walks the 32-byte slots of a directory: the fixed root, or a chain of
// clusters (with a limit on its length, so a loop ends)
class DirectoryCursor {
public:
	DirectoryCursor(Volume &volume, const std::uint32_t directory)
		: volume_{volume}, layout_{volume.layout_}, cluster_{directory} {}

	// The next slot, also a free one (NAME_END, NAME_DELETED); false at the
	// end of the directory, at a broken chain or if the device fails
	// (failed() says which). sector() and offset() say where it is.
	bool next_raw(DirEntry &slot)
	{
		std::uint32_t sector_number;
		if (cluster_ == ROOT) {
			if (slot_ >= layout_.root_entries) {
				return false;
			}
			sector_number = layout_.first_root_sector + slot_ / ENTRIES_PER_SECTOR;
		} else {
			const std::uint32_t per_cluster = layout_.sectors_per_cluster * ENTRIES_PER_SECTOR;
			if (slot_ == per_cluster) {	// on to the next cluster
				std::uint16_t next_cluster;
				if (!volume_.next_cluster(cluster_, next_cluster)) {
					failed_ = true;
					return false;
				}
				if (next_cluster >= CLUSTER_END_MIN) {
					return false;
				}
				if (!layout_.is_data_cluster(next_cluster) || ++clusters_walked_ > layout_.cluster_count) {
					failed_ = true;
					return false;
				}
				cluster_ = next_cluster;
				slot_ = 0;
			}
			if (!layout_.is_data_cluster(cluster_)) {
				failed_ = true;
				return false;
			}
			sector_number = layout_.first_sector_of(cluster_) + slot_ / ENTRIES_PER_SECTOR;
		}
		if (sector_number != loaded_sector_) {
			if (!volume_.device_->read(sector_number, 1, sector_.bytes)) {
				failed_ = true;
				return false;
			}
			loaded_sector_ = sector_number;
		}
		offset_ = (slot_ % ENTRIES_PER_SECTOR) * sizeof(DirEntry);
		memcpy(&slot, sector_.bytes + offset_, sizeof(slot));
		++slot_;
		return true;
	}

	// The next slot in use or deleted: false also at NAME_END
	bool next(DirEntry &slot)
	{
		return next_raw(slot) && slot.name[0] != NAME_END;
	}

	// The next entry fs shows, with its name
	bool next_shown(Found &found)
	{
		DirEntry slot;
		while (next(slot)) {
			if (slot.name[0] == NAME_DELETED) {
				long_name_.reset();
				part_count_ = 0;
				continue;
			}
			if ((slot.attributes & ATTR_LONG_NAME_MASK) == ATTR_LONG_NAME) {
				LongNameEntry part;
				memcpy(&part, &slot, sizeof(part));
				long_name_.add(part);
				remember_part(part);
				continue;
			}
			if ((slot.attributes & ATTR_VOLUME_ID) != 0 || slot.name[0] == NAME_DOT) {
				long_name_.reset();
				part_count_ = 0;
				continue;
			}
			found.entry = slot;
			found.entry_sector = loaded_sector_;
			found.entry_offset = offset_;
			found.part_count = 0;
			if (long_name_.take(slot, found)) {
				found.part_count = part_count_;
				for (std::uint32_t i = 0; i < part_count_; ++i) {
					found.part_sectors[i] = part_sectors_[i];
					found.part_offsets[i] = part_offsets_[i];
				}
			} else {
				put_short_name(slot, found);
			}
			part_count_ = 0;
			return true;
		}
		return false;
	}

	bool failed() const { return failed_; }
	std::uint32_t sector() const { return loaded_sector_; }	// of the last slot
	std::uint32_t offset() const { return offset_; }
	std::uint32_t cluster() const { return cluster_; }	// ROOT, or the last slot's cluster

private:
	// Where a long name's parts are, for remove(): the part with
	// LONG_NAME_LAST starts over
	void remember_part(const LongNameEntry &part)
	{
		if ((part.order & LONG_NAME_LAST) != 0) {
			part_count_ = 0;
		}
		if (part_count_ < LONG_NAME_PARTS) {
			part_sectors_[part_count_] = loaded_sector_;
			part_offsets_[part_count_] = static_cast<std::uint16_t>(offset_);
			++part_count_;
		}
	}

	Volume &volume_;
	const Layout &layout_;
	std::uint32_t cluster_;		// ROOT, or the cluster slot_ is in
	std::uint32_t slot_ = 0;	// in the root, or in cluster_
	std::uint32_t clusters_walked_ = 0;
	std::uint32_t loaded_sector_ = 0xFFFFFFFF;
	std::uint32_t offset_ = 0;	// of the last slot in its sector
	Sector sector_;
	LongName long_name_;
	std::uint32_t part_sectors_[LONG_NAME_PARTS];
	std::uint16_t part_offsets_[LONG_NAME_PARTS];
	std::uint32_t part_count_ = 0;
	bool failed_ = false;
};

// The 8.3 entry name for name, and its case flags; false if name doesn't
// fit 8.3: 1-8 characters, at most one dot and 0-3 after it, the
// characters FAT allows, each part in one case ("new.txt", "NEW.TXT",
// "new.TXT"; not "New.txt": that needs a long name)
bool make_short_name(const std::string_view name, char (&out)[11], std::uint8_t &case_flags)
{
	const auto dot = name.find('.');
	const auto base = name.substr(0, dot);
	const auto extension = dot == std::string_view::npos ? std::string_view{} : name.substr(dot + 1);
	if (base.empty() || base.size() > 8 || extension.size() > 3
		|| (dot != std::string_view::npos && (extension.empty() || extension.find('.') != std::string_view::npos))) {
		return false;
	}
	constexpr std::string_view ALLOWED_SYMBOLS = "!#$%&'()-@^_`{}~";
	case_flags = 0;
	const auto put_part = [&](const std::string_view part, char *to, const std::uint8_t lower_flag) {
		bool has_lower = false;
		bool has_upper = false;
		for (std::uint32_t i = 0; i < part.size(); ++i) {
			const char c = part[i];
			const bool is_lower = c >= 'a' && c <= 'z';
			const bool is_upper = c >= 'A' && c <= 'Z';
			const bool is_digit = c >= '0' && c <= '9';
			if (!is_lower && !is_upper && !is_digit && ALLOWED_SYMBOLS.find(c) == std::string_view::npos) {
				return false;
			}
			has_lower = has_lower || is_lower;
			has_upper = has_upper || is_upper;
			to[i] = is_lower ? static_cast<char>(c - 'a' + 'A') : c;
		}
		if (has_lower && has_upper) {
			return false;
		}
		if (has_lower) {
			case_flags = static_cast<std::uint8_t>(case_flags | lower_flag);
		}
		return true;
	};
	memcpy(out, "           ", sizeof(out));
	return put_part(base, out, LOWER_CASE_NAME) && put_part(extension, out + 8, LOWER_CASE_EXTENSION);
}

// "a/b/c" -> "a/b" and "c"; "c" -> "" and "c"
void split_path(const std::string_view path, std::string_view &parent, std::string_view &name)
{
	const auto slash = path.rfind('/');
	parent = slash == std::string_view::npos ? std::string_view{} : path.substr(0, slash);
	name = slash == std::string_view::npos ? path : path.substr(slash + 1);
}

} // namespace fs::fat16::detail

namespace fs::fat16 {

Refusal check_boot_sector(const std::uint8_t (&sector)[SECTOR_SIZE], const std::uint32_t first_sector,
	const std::uint32_t available, Layout &layout)
{
	if (!detail::has_signature(sector) || !detail::has_jump(sector)) {
		return Refusal::NO_SIGNATURE;
	}
	BootSector boot;
	memcpy(&boot, sector, sizeof(boot));
	if (boot.bytes_per_sector != SECTOR_SIZE) {
		return Refusal::NOT_512_BYTES;
	}
	const std::uint32_t total = boot.total_sectors_16 != 0 ? boot.total_sectors_16 : boot.total_sectors_32;
	const bool is_media_valid = boot.media == 0xF0 || boot.media >= 0xF8;
	if (!detail::is_power_of_two(boot.sectors_per_cluster)
		|| boot.sectors_per_cluster * SECTOR_SIZE > 32 * 1024
		|| boot.reserved_sectors == 0 || boot.fat_count == 0 || boot.root_entries == 0
		|| boot.fat_sectors == 0 || !is_media_valid) {
		return Refusal::BAD_FIELD;
	}
	Layout result{};
	result.first_sector = first_sector;
	result.sector_count = total;
	result.sectors_per_cluster = boot.sectors_per_cluster;
	result.fat_count = boot.fat_count;
	result.fat_sectors = boot.fat_sectors;
	result.first_fat_sector = first_sector + boot.reserved_sectors;
	result.root_entries = boot.root_entries;
	result.root_sectors = (boot.root_entries * sizeof(DirEntry) + SECTOR_SIZE - 1) / SECTOR_SIZE;
	result.first_root_sector = result.first_fat_sector + boot.fat_count * boot.fat_sectors;
	result.first_data_sector = result.first_root_sector + result.root_sectors;
	const std::uint32_t metadata = result.first_data_sector - first_sector;
	if (total <= metadata) {
		return Refusal::BAD_FIELD;
	}
	result.cluster_count = (total - metadata) / boot.sectors_per_cluster;
	if (result.cluster_count < FAT16_MIN_CLUSTERS || result.cluster_count > FAT16_MAX_CLUSTERS) {
		return Refusal::NOT_FAT16;
	}
	// the FAT must have an entry for every cluster (2 bytes each, from 0)
	if (std::uint64_t{boot.fat_sectors} * SECTOR_SIZE < (std::uint64_t{result.cluster_count} + 2) * 2) {
		return Refusal::BAD_FIELD;
	}
	if (total > available) {
		return Refusal::PAST_THE_END;
	}
	if (boot.boot_signature == EXTENDED_BOOT_SIGNATURE) {
		result.volume_id = boot.volume_id;
		memcpy(result.label, boot.volume_label, sizeof(result.label));
	} else {
		memcpy(result.label, "NO NAME    ", sizeof(result.label));
	}
	layout = result;
	return Refusal::NONE;
}

bool Volume::find(qos::storage::BlockDevice &device, Refusal &refusal)
{
	detail::Sector sector;
	if (device.block_size() != SECTOR_SIZE || !device.read(0, 1, sector.bytes)) {
		refusal = Refusal::NO_SIGNATURE;
		return false;
	}
	// A volume without partitions
	refusal = check_boot_sector(sector.bytes, 0, device.block_count(), layout_);
	if (refusal == Refusal::NONE) {
		device_ = &device;
		return true;
	}
	if (refusal != Refusal::NO_SIGNATURE || !detail::has_signature(sector.bytes)) {
		return false;	// a boot sector of something else, or nothing
	}
	// An MBR: the first FAT16 partition
	PartitionEntry partitions[PARTITION_COUNT];
	memcpy(partitions, sector.bytes + PARTITION_TABLE_OFFSET, sizeof(partitions));
	for (const auto &partition : partitions) {
		if (!detail::is_fat16_partition(partition.type) || partition.first_sector == 0
			|| partition.first_sector >= device.block_count()
			|| partition.sector_count > device.block_count() - partition.first_sector) {
			continue;
		}
		detail::Sector boot;
		if (!device.read(partition.first_sector, 1, boot.bytes)) {
			continue;
		}
		refusal = check_boot_sector(boot.bytes, partition.first_sector, partition.sector_count, layout_);
		if (refusal == Refusal::NONE) {
			device_ = &device;
			return true;
		}
	}
	return false;
}

std::string_view Volume::label() const
{
	std::uint32_t length = sizeof(layout_.label);
	while (length > 0 && layout_.label[length - 1] == ' ') {
		--length;
	}
	return std::string_view{layout_.label, length};
}

bool Volume::entry(const std::uint32_t directory, const std::uint32_t index, Found &found)
{
	if (device_ == nullptr) {
		return false;
	}
	detail::DirectoryCursor cursor{*this, directory};
	for (std::uint32_t i = 0; i <= index; ++i) {
		if (!cursor.next_shown(found)) {
			return false;
		}
	}
	return true;
}

bool Volume::lookup(const std::string_view path, Found &found, bool &is_root)
{
	is_root = path.empty();
	if (device_ == nullptr || is_root) {
		return device_ != nullptr;
	}
	std::uint32_t directory = ROOT;
	std::string_view rest = path;
	while (true) {
		const auto slash = rest.find('/');
		const auto part = rest.substr(0, slash);
		if (part.empty()) {
			return false;	// "a//b", "/a", "a/"
		}
		detail::DirectoryCursor cursor{*this, directory};
		bool matched = false;
		while (!matched && cursor.next_shown(found)) {
			Found short_form;
			detail::put_short_name(found.entry, short_form);
			matched = detail::equal_ignoring_case(found.name_view(), part)
				|| detail::equal_ignoring_case(short_form.name_view(), part);
		}
		if (!matched) {
			return false;
		}
		if (slash == std::string_view::npos) {
			return true;
		}
		if (!found.is_directory()) {
			return false;
		}
		directory = found.first_cluster();	// 0 for ".." of a directory in the root: the root
		rest = rest.substr(slash + 1);
	}
}

bool Volume::read(const DirEntry &file, const std::uint32_t offset, void *buffer, const std::uint32_t count,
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
	// to the cluster that holds offset
	std::uint32_t cluster = file.first_cluster;
	for (std::uint32_t skip = offset / cluster_bytes; skip > 0; --skip) {
		std::uint16_t next;
		if (!layout_.is_data_cluster(cluster) || !next_cluster(cluster, next)) {
			return false;
		}
		cluster = next;
	}
	auto *out = static_cast<std::uint8_t *>(buffer);
	std::uint32_t position = offset;
	while (done < wanted) {
		if (!layout_.is_data_cluster(cluster)) {
			return false;	// ends early, free, bad or out of the volume
		}
		const std::uint32_t in_cluster = position % cluster_bytes;
		std::uint32_t sector = layout_.first_sector_of(cluster) + in_cluster / SECTOR_SIZE;
		std::uint32_t in_sector = in_cluster % SECTOR_SIZE;
		std::uint32_t left_in_cluster = cluster_bytes - in_cluster;
		while (done < wanted && left_in_cluster > 0) {
			const std::uint32_t remaining = wanted - done;
			if (in_sector == 0 && remaining >= SECTOR_SIZE) {
				// whole sectors straight into the caller's buffer
				std::uint32_t sectors = remaining / SECTOR_SIZE;
				if (sectors > left_in_cluster / SECTOR_SIZE) {
					sectors = left_in_cluster / SECTOR_SIZE;
				}
				if (!device_->read(sector, sectors, out + done)) {
					return false;
				}
				done += sectors * SECTOR_SIZE;
				sector += sectors;
				left_in_cluster -= sectors * SECTOR_SIZE;
			} else {
				detail::Sector partial;
				if (!device_->read(sector, 1, partial.bytes)) {
					return false;
				}
				std::uint32_t piece = SECTOR_SIZE - in_sector;
				if (piece > remaining) {
					piece = remaining;
				}
				memcpy(out + done, partial.bytes + in_sector, piece);
				done += piece;
				++sector;
				left_in_cluster -= SECTOR_SIZE - in_sector;
				in_sector = 0;
			}
		}
		position = offset + done;
		if (done < wanted) {
			std::uint16_t next;
			if (!next_cluster(cluster, next)) {
				return false;
			}
			cluster = next;
		}
	}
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
	Found file;
	bool is_root = false;
	if (!lookup(path, file, is_root) || is_root || file.is_directory() || offset > file.entry.size) {
		return false;
	}
	if (count == 0) {
		return true;
	}
	const std::uint32_t cluster_bytes = layout_.cluster_bytes();
	const auto *in = static_cast<const std::uint8_t *>(data);
	std::uint16_t first = file.entry.first_cluster;
	// to the cluster that holds offset: previous is the one before it (0:
	// none), current 0 if the chain ends there (offset at its end)
	std::uint32_t previous = 0;
	std::uint32_t current = first;
	for (std::uint32_t skip = offset / cluster_bytes; skip > 0; --skip) {
		std::uint16_t next;
		if (!layout_.is_data_cluster(current) || !next_cluster(current, next)) {
			return false;	// shorter than the size says
		}
		previous = current;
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
			// a new cluster: its data first, then it ends the chain, then
			// the one before (or the directory entry, at the end) points to it
			std::uint32_t fresh;
			if (!find_free_cluster(fresh)) {
				break;	// full: what fits
			}
			if (!write_in_cluster(fresh, in_cluster, in + done, piece) || !set_cluster(fresh, CLUSTER_END)
				|| (previous != 0 && !set_cluster(previous, static_cast<std::uint16_t>(fresh)))) {
				ok = false;
				break;
			}
			if (previous == 0) {
				first = static_cast<std::uint16_t>(fresh);
			}
			current = fresh;
		} else if (!layout_.is_data_cluster(current) || !write_in_cluster(current, in_cluster, in + done, piece)) {
			ok = false;
			break;
		}
		done += piece;
		in_cluster = 0;
		if (done < count) {
			std::uint16_t next;
			if (!next_cluster(current, next)) {
				ok = false;
				break;
			}
			previous = current;
			current = next >= CLUSTER_END_MIN ? 0 : next;
		}
	}
	// the size last; also after a failure, for what was written and linked
	const std::uint32_t end = offset + done;
	if (end > file.entry.size || first != file.entry.first_cluster) {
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
	detail::split_path(path, parent, name);
	DirEntry entry{};
	if (!detail::make_short_name(name, entry.name, entry.case_flags)) {
		return false;
	}
	entry.attributes = ATTR_ARCHIVE;
	// modules can't read the clock yet: the earliest valid date, 1980-01-01 0:00
	entry.written_date = EARLIEST_DATE;
	entry.created_date = EARLIEST_DATE;
	entry.accessed_date = EARLIEST_DATE;
	const qos::SpinLock::HoldKeepingInterrupts hold{write_lock_};
	Found found;
	bool is_root = false;
	if (lookup(path, found, is_root)) {
		return false;	// there is something by that name (long or 8.3)
	}
	std::uint32_t directory = ROOT;
	if (!parent.empty()) {
		if (!lookup(parent, found, is_root) || !found.is_directory()) {
			return false;
		}
		directory = found.first_cluster();
	}
	std::uint32_t sector;
	std::uint32_t offset;
	return free_slot(directory, sector, offset) && write_slot(sector, offset, entry);
}

bool Volume::remove(const std::string_view path)
{
	if (device_ == nullptr) {
		return false;
	}
	const qos::SpinLock::HoldKeepingInterrupts hold{write_lock_};
	Found file;
	bool is_root = false;
	if (!lookup(path, file, is_root) || is_root || file.is_directory()) {
		return false;
	}
	// the entry and its long name's parts first, then its clusters: cut
	// short, at most clusters stay taken that no file owns
	return delete_entry(file) && free_chain(file.entry.first_cluster);
}

bool Volume::delete_entry(const Found &file, const bool keep_entry)
{
	if (!keep_entry) {
		DirEntry deleted = file.entry;
		deleted.name[0] = NAME_DELETED;
		if (!write_slot(file.entry_sector, file.entry_offset, deleted)) {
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
	for (std::uint32_t freed = 0; layout_.is_data_cluster(cluster) && freed < layout_.cluster_count; ++freed) {
		std::uint16_t next;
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
	detail::split_path(to, parent, name);
	char short_name[11];
	std::uint8_t case_flags;
	if (!detail::make_short_name(name, short_name, case_flags)) {
		return false;
	}
	const qos::SpinLock::HoldKeepingInterrupts hold{write_lock_};
	Found file;
	bool is_root = false;
	if (!lookup(from, file, is_root) || is_root || file.is_directory()) {
		return false;
	}
	std::uint32_t directory = ROOT;
	Found found;
	if (!parent.empty()) {
		if (!lookup(parent, found, is_root) || !found.is_directory()) {
			return false;
		}
		directory = found.first_cluster();
	}
	DirEntry entry = file.entry;
	memcpy(entry.name, short_name, sizeof(entry.name));
	entry.case_flags = case_flags;
	// a file by the new name (not this one, by another name or case): the
	// new entry goes over its entry (its long name deleted), then its
	// clusters are freed, then the old entry deleted
	if (lookup(to, found, is_root)) {
		if (found.is_directory()) {
			return false;
		}
		const bool is_same = found.entry_sector == file.entry_sector && found.entry_offset == file.entry_offset;
		if (!is_same) {
			return write_slot(found.entry_sector, found.entry_offset, entry) && delete_entry(found, true)
				&& free_chain(found.entry.first_cluster) && delete_entry(file);
		}
	}
	// else a free slot: the new entry first, then the old one (and its long
	// name) deleted
	std::uint32_t sector;
	std::uint32_t offset;
	return free_slot(directory, sector, offset) && write_slot(sector, offset, entry) && delete_entry(file);
}

bool Volume::free_slot(const std::uint32_t directory, std::uint32_t &sector, std::uint32_t &offset)
{
	detail::DirectoryCursor cursor{*this, directory};
	DirEntry slot;
	while (cursor.next_raw(slot)) {
		if (slot.name[0] == NAME_END || slot.name[0] == NAME_DELETED) {
			sector = cursor.sector();
			offset = cursor.offset();
			return true;
		}
	}
	if (cursor.failed() || directory == ROOT) {
		return false;	// the root has a fixed size
	}
	// a subdirectory grows by a cluster of zeros (free slots up to its end)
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
	if (!set_cluster(fresh, CLUSTER_END) || !set_cluster(cursor.cluster(), static_cast<std::uint16_t>(fresh))) {
		return false;
	}
	sector = layout_.first_sector_of(fresh);
	offset = 0;
	return true;
}

bool Volume::write_slot(const std::uint32_t sector, const std::uint32_t offset, const DirEntry &entry)
{
	detail::Sector work;
	if (!device_->read(sector, 1, work.bytes)) {
		return false;
	}
	memcpy(work.bytes + offset, &entry, sizeof(entry));
	return device_->write(sector, 1, work.bytes);
}

bool Volume::mark_deleted(const std::uint32_t sector, const std::uint32_t offset)
{
	detail::Sector work;
	if (!device_->read(sector, 1, work.bytes)) {
		return false;
	}
	work.bytes[offset] = static_cast<std::uint8_t>(NAME_DELETED);
	return device_->write(sector, 1, work.bytes);
}

bool Volume::set_cluster(const std::uint32_t cluster, const std::uint16_t value)
{
	const std::uint32_t offset = cluster * 2;
	for (std::uint32_t copy = 0; copy < layout_.fat_count; ++copy) {
		const std::uint32_t sector = layout_.first_fat_sector + copy * layout_.fat_sectors + offset / SECTOR_SIZE;
		detail::Sector work;
		if (!device_->read(sector, 1, work.bytes)) {
			return false;
		}
		memcpy(work.bytes + offset % SECTOR_SIZE, &value, sizeof(value));
		if (!device_->write(sector, 1, work.bytes)) {
			return false;
		}
	}
	return true;
}

bool Volume::find_free_cluster(std::uint32_t &cluster)
{
	constexpr std::uint32_t PER_SECTOR = SECTOR_SIZE / 2;
	const std::uint32_t clusters = layout_.cluster_count;
	std::uint32_t candidate = layout_.is_data_cluster(free_hint_) ? free_hint_ : FIRST_CLUSTER;
	detail::Sector work;
	std::uint32_t loaded = 0xFFFFFFFF;
	for (std::uint32_t tried = 0; tried < clusters; ++tried) {
		const std::uint32_t sector = layout_.first_fat_sector + candidate / PER_SECTOR;
		if (sector != loaded) {
			if (!device_->read(sector, 1, work.bytes)) {
				return false;
			}
			loaded = sector;
		}
		std::uint16_t value;
		memcpy(&value, work.bytes + (candidate % PER_SECTOR) * 2, sizeof(value));
		if (value == CLUSTER_FREE) {
			cluster = candidate;
			free_hint_ = candidate + 1;	// this one is taken next (set_cluster)
			return true;
		}
		candidate = candidate == layout_.last_cluster() ? FIRST_CLUSTER : candidate + 1;
	}
	return false;
}

bool Volume::write_in_cluster(const std::uint32_t cluster, const std::uint32_t in_cluster, const std::uint8_t *data,
	const std::uint32_t count)
{
	std::uint32_t sector = layout_.first_sector_of(cluster) + in_cluster / SECTOR_SIZE;
	std::uint32_t in_sector = in_cluster % SECTOR_SIZE;
	std::uint32_t written = 0;
	while (written < count) {
		const std::uint32_t remaining = count - written;
		if (in_sector == 0 && remaining >= SECTOR_SIZE) {
			const std::uint32_t sectors = remaining / SECTOR_SIZE;	// within the cluster: count fits it
			if (!device_->write(sector, sectors, data + written)) {
				return false;
			}
			written += sectors * SECTOR_SIZE;
			sector += sectors;
		} else {
			detail::Sector work;
			if (!device_->read(sector, 1, work.bytes)) {
				return false;
			}
			std::uint32_t piece = SECTOR_SIZE - in_sector;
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

bool Volume::update_entry(const Found &file, const std::uint32_t size, const std::uint16_t first_cluster)
{
	detail::Sector work;
	if (!device_->read(file.entry_sector, 1, work.bytes)) {
		return false;
	}
	DirEntry entry;
	memcpy(&entry, work.bytes + file.entry_offset, sizeof(entry));
	entry.size = size;
	entry.first_cluster = first_cluster;
	memcpy(work.bytes + file.entry_offset, &entry, sizeof(entry));
	return device_->write(file.entry_sector, 1, work.bytes);
}

bool Volume::next_cluster(const std::uint32_t cluster, std::uint16_t &next)
{
	if (device_ == nullptr || cluster > layout_.last_cluster()) {
		return false;
	}
	const std::uint32_t offset = cluster * 2;
	detail::Sector sector;
	if (!device_->read(layout_.first_fat_sector + offset / SECTOR_SIZE, 1, sector.bytes)) {
		return false;
	}
	memcpy(&next, sector.bytes + offset % SECTOR_SIZE, sizeof(next));
	return true;
}

} // namespace fs::fat16
