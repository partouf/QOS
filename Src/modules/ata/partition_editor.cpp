// Changing a partition table (see partition_editor.h). An MBR is sector 0:
// its four entries of 16 bytes at 0x1BE (status, CHS of the first sector,
// type, CHS of the last, the first sector and the size as 32-bit LBAs). A
// GPT is a protective MBR, a header at sector 1 and its entry array, and
// the same array and a header at the end of the disk: the backup header
// in the last sector, its array just before it (UEFI 2.10 chapter 5).
#include "partition_editor.h"

#include "crc32.h"
#include "partition_formats.h"

#include <algorithm>
#include <cstring>

namespace qos::storage::partition_editor::detail {

namespace partition_table = qos::storage::partition_table;

constexpr std::uint32_t SECTOR = partition_table::SECTOR_SIZE;
constexpr std::uint64_t MBR_LIMIT = std::uint64_t{1} << 32;	// MBR sector numbers are 32 bits
constexpr std::uint32_t GPT_REVISION = 0x00010000;	// 1.0
constexpr std::uint32_t GPT_HEADER_SIZE = 92;

void write_16(std::uint8_t *at, const std::uint16_t value)
{
	at[0] = static_cast<std::uint8_t>(value);
	at[1] = static_cast<std::uint8_t>(value >> 8);
}

void write_32(std::uint8_t *at, const std::uint32_t value)
{
	write_16(at, static_cast<std::uint16_t>(value));
	write_16(at + 2, static_cast<std::uint16_t>(value >> 16));
}

void write_64(std::uint8_t *at, const std::uint64_t value)
{
	write_32(at, static_cast<std::uint32_t>(value));
	write_32(at + 4, static_cast<std::uint32_t>(value >> 32));
}

// An MBR entry's CHS address of sector lba, for a geometry of 255 heads
// and 63 sectors per track; past cylinder 1023 the largest there is
void write_chs(std::uint8_t *at, const std::uint64_t lba)
{
	constexpr std::uint64_t HEADS = 255;
	constexpr std::uint64_t SECTORS_PER_TRACK = 63;
	const auto cylinder = lba / (HEADS * SECTORS_PER_TRACK);
	if (cylinder > 1023) {
		at[0] = 0xFE;
		at[1] = 0xFF;
		at[2] = 0xFF;
		return;
	}
	const auto head = lba / SECTORS_PER_TRACK % HEADS;
	const auto sector = lba % SECTORS_PER_TRACK + 1;
	at[0] = static_cast<std::uint8_t>(head);
	at[1] = static_cast<std::uint8_t>(sector | (cylinder >> 2 & 0xC0));
	at[2] = static_cast<std::uint8_t>(cylinder);
}

void write_mbr_entry(std::uint8_t *entry, const std::uint8_t status, const std::uint8_t type, const std::uint64_t first,
	const std::uint64_t sectors)
{
	entry[0] = status;
	write_chs(entry + 1, first);
	entry[4] = type;
	write_chs(entry + 5, first + sectors - 1);
	write_32(entry + 8, static_cast<std::uint32_t>(first));
	write_32(entry + 12, static_cast<std::uint32_t>(sectors));
}

void write_boot_signature(std::uint8_t *sector)
{
	sector[510] = 0x55;
	sector[511] = 0xAA;
}

bool is_zero_guid(const std::uint8_t (&guid)[16])
{
	return std::ranges::all_of(guid, [](const std::uint8_t byte) { return byte == 0; });
}

// A type an MBR entry of a partition may have: not empty, not a container
// of logical partitions, not a GPT's protective entry
bool is_valid_mbr_type(const std::uint8_t type)
{
	return type != 0 && type != partition_table::mbr::TYPE_GPT_PROTECTIVE && !partition_table::mbr::is_extended(type);
}

bool is_valid_name(const std::string_view name)
{
	return name.size() <= partition_table::NAME_LENGTH
		&& std::ranges::all_of(name, [](const char c) { return c > 0 && static_cast<unsigned char>(c) < 0x80; });
}

bool overlaps(const std::uint64_t first_a, const std::uint64_t sectors_a, const std::uint64_t first_b,
	const std::uint64_t sectors_b)
{
	return first_a < first_b + sectors_b && first_b < first_a + sectors_a;
}

// The same partition: where it is and of which type
bool is_same(const partition_table::Partition &a, const partition_table::Partition &b)
{
	return a.first_sector == b.first_sector && a.sectors == b.sectors && a.mbr_type == b.mbr_type
		&& std::memcmp(a.type_guid, b.type_guid, sizeof(a.type_guid)) == 0;
}

bool has_same(const std::vector<partition_table::Partition> &partitions, const partition_table::Partition &partition)
{
	return std::ranges::any_of(partitions,
		[&](const partition_table::Partition &other) { return is_same(other, partition); });
}

} // namespace qos::storage::partition_editor::detail

namespace qos::storage::partition_editor {

void mark_random_guid(std::uint8_t (&guid)[16])
{
	// time_hi_and_version is little endian on disk: its top 4 bits, the
	// version, are byte 7's; the variant (binary 10) tops byte 8
	guid[7] = static_cast<std::uint8_t>((guid[7] & 0x0F) | 0x40);
	guid[8] = static_cast<std::uint8_t>((guid[8] & 0x3F) | 0x80);
}

Result Editor::load(partition_table::SectorReader &reader)
{
	block_sectors_ = reader.block_sectors();
	disk_blocks_ = reader.sectors() / block_sectors_;
	if (disk_blocks_ == 0 || !reader.read(0, sector0_)) {
		return Result::UNREADABLE;
	}
	std::vector<partition_table::Partition> found(partition_table::MAX_PARTITIONS);
	const auto table = partition_table::read(reader, found);
	found.resize(table.count);
	loaded_ = found;
	// An empty MBR is no table to the reader, but one to add to
	const bool is_empty_mbr = table.scheme == partition_table::Scheme::NONE && partition_table::is_empty_mbr(sector0_);
	loaded_scheme_ = is_empty_mbr ? partition_table::Scheme::MBR : table.scheme;
	scheme_ = loaded_scheme_;
	if (scheme_ == partition_table::Scheme::MBR) {
		for (const auto &partition : loaded_) {
			if ((partition.flags & partition_table::LOGICAL) != 0) {
				logical_.push_back(partition);
				logical_.back().first_sector /= block_sectors_;
				logical_.back().sectors /= block_sectors_;
			}
		}
	}
	if (scheme_ != partition_table::Scheme::GPT) {
		return Result::DONE;
	}
	partition_table::BlockReader blocks{reader};
	return load_gpt(blocks);
}

Result Editor::load_gpt(partition_table::SectorReader &reader)
{
	partition_table::gpt::Header primary{};
	if (partition_table::gpt::read_header(reader, partition_table::gpt::PRIMARY_LBA, primary)
		&& load_array(reader, partition_table::gpt::PRIMARY_LBA)) {
		old_backup_header_ = primary.alternate_lba;
		entries_lba_ = primary.entries_lba;
	} else if (load_array(reader, disk_blocks_ - 1)) {
		old_backup_header_ = disk_blocks_ - 1;
		entries_lba_ = partition_table::gpt::PRIMARY_LBA + 1;	// where the primary's array belongs
	} else {
		return Result::UNREADABLE;	// the reader found one valid: it can't be read now
	}
	if (entries_lba_ + gpt_array_blocks() > first_usable_ || disk_blocks_ < 2 * (gpt_array_blocks() + 1) + 1) {
		return Result::OUT_OF_BOUNDS;
	}
	for (const auto &partition : own_partitions()) {
		if (partition.first_sector + partition.sectors - 1 > gpt_last_usable()) {
			return Result::OUT_OF_BOUNDS;
		}
	}
	return Result::DONE;
}

bool Editor::load_array(partition_table::SectorReader &reader, const std::uint64_t header_lba)
{
	partition_table::gpt::Header header{};
	if (!partition_table::gpt::read_header(reader, header_lba, header)) {
		return false;
	}
	const auto sectors = partition_table::gpt::array_sectors(header);
	const std::size_t bytes = std::size_t{header.entry_count} * header.entry_size;
	std::vector<std::uint8_t> array(sectors * detail::SECTOR);
	for (std::uint64_t i = 0; i < sectors; ++i) {
		if (!reader.read_within(header.entries_lba, i, array.data() + i * detail::SECTOR)) {
			return false;
		}
	}
	array.resize(bytes);
	if (crc32::finish(crc32::update(crc32::START, array.data(), bytes)) != header.entries_crc) {
		return false;
	}
	entries_ = std::move(array);
	entry_count_ = header.entry_count;
	entry_size_ = header.entry_size;
	first_usable_ = header.first_usable;
	std::memcpy(disk_guid_, header.disk_guid, sizeof(disk_guid_));
	return true;
}

Result Editor::create_mbr(const std::uint32_t signature)
{
	const auto kept_signature = loaded_scheme_ == partition_table::Scheme::MBR
		? partition_table::read_32(sector0_ + partition_table::mbr::SIGNATURE_OFFSET) : 0u;
	is_clearing_gpt_ = loaded_scheme_ == partition_table::Scheme::GPT;
	std::memset(sector0_ + partition_table::mbr::SIGNATURE_OFFSET, 0,
		detail::SECTOR - partition_table::mbr::SIGNATURE_OFFSET);
	detail::write_32(sector0_ + partition_table::mbr::SIGNATURE_OFFSET, kept_signature != 0 ? kept_signature : signature);
	detail::write_boot_signature(sector0_);
	logical_.clear();
	entries_.clear();
	scheme_ = partition_table::Scheme::MBR;
	return Result::DONE;
}

Result Editor::create_gpt(const std::uint8_t (&disk_guid)[16])
{
	entry_count_ = GPT_ENTRIES;
	entry_size_ = GPT_ENTRY_SIZE;
	const auto array_blocks = gpt_array_blocks();
	// MBR, header and array at the start, array and header at the end, a sector between
	if (disk_blocks_ < 2 * (array_blocks + 1) + 2) {
		return Result::DISK_TOO_SMALL;
	}
	entries_.assign(std::size_t{entry_count_} * entry_size_, 0);
	entries_lba_ = partition_table::gpt::PRIMARY_LBA + 1;
	first_usable_ = entries_lba_ + array_blocks;
	std::memcpy(disk_guid_, disk_guid, sizeof(disk_guid_));

	// The protective MBR: one entry of type 0xEE over the disk (as far as 32 bits reach)
	std::memset(sector0_ + partition_table::mbr::SIGNATURE_OFFSET, 0,
		detail::SECTOR - partition_table::mbr::SIGNATURE_OFFSET);
	const auto covered = std::min(disk_blocks_ - 1, detail::MBR_LIMIT - 1);
	detail::write_mbr_entry(sector0_ + partition_table::mbr::ENTRIES_OFFSET, 0,
		partition_table::mbr::TYPE_GPT_PROTECTIVE, 1, covered);
	detail::write_boot_signature(sector0_);
	logical_.clear();
	is_clearing_gpt_ = false;
	scheme_ = partition_table::Scheme::GPT;
	return Result::DONE;
}

std::vector<partition_table::Partition> Editor::partitions() const
{
	auto result = own_partitions();
	for (auto &partition : result) {
		partition.first_sector *= block_sectors_;
		partition.sectors *= block_sectors_;
	}
	return result;
}

std::vector<partition_table::Partition> Editor::own_partitions() const
{
	std::vector<partition_table::Partition> result;
	if (scheme_ == partition_table::Scheme::MBR) {
		partition_table::mbr::Entry entries[partition_table::mbr::ENTRIES];
		partition_table::mbr::read_entries(sector0_, entries);
		for (std::uint32_t i = 0; i < partition_table::mbr::ENTRIES; ++i) {
			const auto &entry = entries[i];
			if (!entry.is_used() || partition_table::mbr::is_extended(entry.type)) {
				continue;
			}
			partition_table::Partition partition{};
			partition.first_sector = entry.first_sector;
			partition.sectors = entry.sectors;
			partition.number = i + 1;
			partition.mbr_type = entry.type;
			partition.flags = entry.status == partition_table::mbr::STATUS_ACTIVE ? partition_table::ACTIVE : 0;
			result.push_back(partition);
		}
		result.insert(result.end(), logical_.begin(), logical_.end());
	} else if (scheme_ == partition_table::Scheme::GPT) {
		for (std::uint32_t index = 0; index < entry_count_; ++index) {
			const auto *entry = entries_.data() + std::size_t{index} * entry_size_;
			if (!partition_table::gpt::is_unused(entry)) {
				result.push_back(partition_table::gpt::partition_of(entry, index));
			}
		}
	}
	return result;
}

bool Editor::is_free(const std::uint64_t first, const std::uint64_t blocks, const std::uint32_t except_number) const
{
	for (const auto &partition : own_partitions()) {
		if (partition.number != except_number
			&& detail::overlaps(first, blocks, partition.first_sector, partition.sectors)) {
			return false;
		}
	}
	if (scheme_ == partition_table::Scheme::MBR) {	// an extended partition is taken as a whole
		partition_table::mbr::Entry entries[partition_table::mbr::ENTRIES];
		partition_table::mbr::read_entries(sector0_, entries);
		for (const auto &entry : entries) {
			if (entry.is_used() && partition_table::mbr::is_extended(entry.type)
				&& detail::overlaps(first, blocks, entry.first_sector, entry.sectors)) {
				return false;
			}
		}
	}
	return true;
}

std::uint8_t *Editor::mbr_entry(const std::uint32_t number)
{
	return sector0_ + partition_table::mbr::ENTRIES_OFFSET + (number - 1) * partition_table::mbr::ENTRY_SIZE;
}

const std::uint8_t *Editor::mbr_entry(const std::uint32_t number) const
{
	return sector0_ + partition_table::mbr::ENTRIES_OFFSET + (number - 1) * partition_table::mbr::ENTRY_SIZE;
}

// A used GPT entry; nullptr if there is none with that number
std::uint8_t *Editor::gpt_entry(const std::uint32_t number)
{
	if (number == 0 || number > entry_count_) {
		return nullptr;
	}
	auto *entry = entries_.data() + std::size_t{number - 1} * entry_size_;
	return partition_table::gpt::is_unused(entry) ? nullptr : entry;
}

std::uint64_t Editor::gpt_array_blocks() const
{
	const auto block_bytes = std::uint64_t{detail::SECTOR} * block_sectors_;
	return (std::uint64_t{entry_count_} * entry_size_ + block_bytes - 1) / block_bytes;
}

// The backup header in the last sector, its array before it
std::uint64_t Editor::gpt_last_usable() const
{
	return disk_blocks_ - 1 - gpt_array_blocks() - 1;
}

Result Editor::add(const NewPartition &partition, std::uint32_t &number)
{
	const auto first = partition.first_sector / block_sectors_;
	const auto blocks = partition.sectors / block_sectors_;
	if (scheme_ == partition_table::Scheme::NONE) {
		return Result::NO_TABLE;
	}
	if (partition.sectors == 0 || partition.first_sector + partition.sectors < partition.first_sector) {
		return Result::OUT_OF_BOUNDS;
	}
	if (partition.first_sector % block_sectors_ != 0 || partition.sectors % block_sectors_ != 0) {
		return Result::NOT_WHOLE_BLOCKS;
	}
	if (scheme_ == partition_table::Scheme::MBR) {
		if (!detail::is_valid_mbr_type(partition.mbr_type)) {
			return Result::BAD_TYPE;
		}
		if (first < 1 || first + blocks > std::min(disk_blocks_, detail::MBR_LIMIT)) {
			return Result::OUT_OF_BOUNDS;
		}
		if (!is_free(first, blocks, 0)) {
			return Result::OVERLAPS;
		}
		partition_table::mbr::Entry entries[partition_table::mbr::ENTRIES];
		partition_table::mbr::read_entries(sector0_, entries);
		const auto *free = std::ranges::find_if(entries, [](const auto &entry) { return !entry.is_used(); });
		if (free == std::end(entries)) {
			return Result::NO_FREE_ENTRY;
		}
		number = static_cast<std::uint32_t>(free - std::begin(entries)) + 1;
		if (partition.is_active) {
			for (std::uint32_t other = 1; other <= partition_table::mbr::ENTRIES; ++other) {
				mbr_entry(other)[0] = 0;
			}
		}
		detail::write_mbr_entry(mbr_entry(number), partition.is_active ? partition_table::mbr::STATUS_ACTIVE : 0,
			partition.mbr_type, first, blocks);
		return Result::DONE;
	}
	if (detail::is_zero_guid(partition.type_guid)) {
		return Result::BAD_TYPE;
	}
	if (!detail::is_valid_name(partition.name)) {
		return Result::BAD_NAME;
	}
	if (first < first_usable_ || first + blocks - 1 > gpt_last_usable()) {
		return Result::OUT_OF_BOUNDS;
	}
	if (!is_free(first, blocks, 0)) {
		return Result::OVERLAPS;
	}
	std::uint32_t index = 0;
	while (index < entry_count_ && !partition_table::gpt::is_unused(entries_.data() + std::size_t{index} * entry_size_)) {
		++index;
	}
	if (index == entry_count_) {
		return Result::NO_FREE_ENTRY;
	}
	auto *entry = entries_.data() + std::size_t{index} * entry_size_;
	std::memset(entry, 0, entry_size_);
	std::memcpy(entry, partition.type_guid, 16);
	std::memcpy(entry + 0x10, partition.unique_guid, 16);
	detail::write_64(entry + 0x20, first);
	detail::write_64(entry + 0x28, first + blocks - 1);
	detail::write_64(entry + 0x30, partition.is_active ? GPT_LEGACY_BOOTABLE : 0);
	for (std::size_t i = 0; i < partition.name.size(); ++i) {	// UTF-16LE: ASCII as is
		detail::write_16(entry + partition_table::gpt::ENTRY_NAME_OFFSET + 2 * i,
			static_cast<std::uint16_t>(partition.name[i]));
	}
	number = index + 1;
	return Result::DONE;
}

Result Editor::remove(const std::uint32_t number)
{
	if (scheme_ == partition_table::Scheme::NONE) {
		return Result::NO_TABLE;
	}
	if (scheme_ == partition_table::Scheme::GPT) {
		auto *entry = gpt_entry(number);
		if (entry == nullptr) {
			return Result::NO_SUCH_PARTITION;
		}
		std::memset(entry, 0, entry_size_);
		return Result::DONE;
	}
	if (number > partition_table::mbr::ENTRIES) {
		return std::ranges::any_of(logical_, [&](const auto &partition) { return partition.number == number; })
			? Result::LOGICAL : Result::NO_SUCH_PARTITION;
	}
	if (number == 0) {
		return Result::NO_SUCH_PARTITION;
	}
	auto *entry = mbr_entry(number);
	const partition_table::mbr::Entry fields{entry[0], entry[4], partition_table::read_32(entry + 8),
		partition_table::read_32(entry + 12)};
	if (!fields.is_used()) {
		return Result::NO_SUCH_PARTITION;
	}
	if (partition_table::mbr::is_extended(fields.type) && !logical_.empty()) {
		return Result::LOGICAL;	// it holds logical partitions
	}
	std::memset(entry, 0, partition_table::mbr::ENTRY_SIZE);
	return Result::DONE;
}

Result Editor::set_type(const std::uint32_t number, const PartitionType &type)
{
	if (scheme_ == partition_table::Scheme::NONE) {
		return Result::NO_TABLE;
	}
	if (scheme_ == partition_table::Scheme::GPT) {
		auto *entry = gpt_entry(number);
		if (entry == nullptr) {
			return Result::NO_SUCH_PARTITION;
		}
		if (detail::is_zero_guid(type.guid)) {
			return Result::BAD_TYPE;
		}
		std::memcpy(entry, type.guid, 16);
		return Result::DONE;
	}
	const bool exists = std::ranges::any_of(partitions(), [&](const auto &partition) { return partition.number == number; });
	if (number == 0 || number > partition_table::mbr::ENTRIES) {
		return exists ? Result::LOGICAL : Result::NO_SUCH_PARTITION;
	}
	auto *entry = mbr_entry(number);
	if (partition_table::mbr::is_extended(entry[4])) {
		return Result::LOGICAL;
	}
	if (!exists) {
		return Result::NO_SUCH_PARTITION;
	}
	if (!detail::is_valid_mbr_type(type.mbr_type)) {
		return Result::BAD_TYPE;
	}
	entry[4] = type.mbr_type;
	return Result::DONE;
}

Result Editor::set_active(const std::uint32_t number, const bool is_active)
{
	if (scheme_ == partition_table::Scheme::NONE) {
		return Result::NO_TABLE;
	}
	if (scheme_ == partition_table::Scheme::GPT) {
		auto *entry = gpt_entry(number);
		if (entry == nullptr) {
			return Result::NO_SUCH_PARTITION;
		}
		const auto attributes = partition_table::read_64(entry + 0x30);
		detail::write_64(entry + 0x30, is_active ? attributes | GPT_LEGACY_BOOTABLE : attributes & ~GPT_LEGACY_BOOTABLE);
		return Result::DONE;
	}
	const bool exists = std::ranges::any_of(partitions(), [&](const auto &partition) { return partition.number == number; });
	if (number == 0 || number > partition_table::mbr::ENTRIES) {
		return exists ? Result::LOGICAL : Result::NO_SUCH_PARTITION;
	}
	if (partition_table::mbr::is_extended(mbr_entry(number)[4])) {
		return Result::LOGICAL;
	}
	if (!exists) {
		return Result::NO_SUCH_PARTITION;
	}
	if (is_active) {	// one active partition: the others are cleared
		for (std::uint32_t other = 1; other <= partition_table::mbr::ENTRIES; ++other) {
			mbr_entry(other)[0] = 0;
		}
	}
	mbr_entry(number)[0] = is_active ? partition_table::mbr::STATUS_ACTIVE : 0;
	return Result::DONE;
}

std::vector<std::uint8_t> Editor::gpt_header(const bool is_primary, const std::uint32_t entries_crc) const
{
	const auto backup_header = disk_blocks_ - 1;
	const auto backup_array = backup_header - gpt_array_blocks();
	std::vector<std::uint8_t> sector(std::size_t{detail::SECTOR} * block_sectors_, 0);
	auto *at = sector.data();
	std::memcpy(at, partition_table::gpt::SIGNATURE, sizeof(partition_table::gpt::SIGNATURE));
	detail::write_32(at + 0x08, detail::GPT_REVISION);
	detail::write_32(at + 0x0C, detail::GPT_HEADER_SIZE);
	detail::write_64(at + 0x18, is_primary ? partition_table::gpt::PRIMARY_LBA : backup_header);
	detail::write_64(at + 0x20, is_primary ? backup_header : partition_table::gpt::PRIMARY_LBA);
	detail::write_64(at + 0x28, first_usable_);
	detail::write_64(at + 0x30, gpt_last_usable());
	std::memcpy(at + 0x38, disk_guid_, sizeof(disk_guid_));
	detail::write_64(at + 0x48, is_primary ? entries_lba_ : backup_array);
	detail::write_32(at + 0x50, entry_count_);
	detail::write_32(at + 0x54, entry_size_);
	detail::write_32(at + 0x58, entries_crc);
	detail::write_32(at + partition_table::gpt::HEADER_CRC_OFFSET,
		crc32::finish(crc32::update(crc32::START, at, detail::GPT_HEADER_SIZE)));
	return sector;
}

std::vector<Run> Editor::runs() const
{
	std::vector<Run> result;
	const auto block_bytes = std::size_t{detail::SECTOR} * block_sectors_;
	const std::vector<std::uint8_t> sector0(std::begin(sector0_), std::end(sector0_));
	if (scheme_ == partition_table::Scheme::MBR) {
		result.push_back(Run{0, sector0});
		if (is_clearing_gpt_) {	// the old GPT's headers, so nothing takes it for one
			result.push_back(Run{partition_table::gpt::PRIMARY_LBA * block_sectors_, std::vector<std::uint8_t>(block_bytes, 0)});
			if (old_backup_header_ > partition_table::gpt::PRIMARY_LBA && old_backup_header_ < disk_blocks_) {
				result.push_back(Run{old_backup_header_ * block_sectors_, std::vector<std::uint8_t>(block_bytes, 0)});
			}
		}
		return result;
	}
	if (scheme_ != partition_table::Scheme::GPT) {
		return result;
	}
	const auto crc = crc32::finish(crc32::update(crc32::START, entries_.data(), entries_.size()));
	std::vector<std::uint8_t> array(gpt_array_blocks() * block_bytes, 0);
	std::ranges::copy(entries_, array.begin());
	// The primary first, then the backup: a write cut off midway leaves one valid
	result.push_back(Run{entries_lba_ * block_sectors_, array});
	result.push_back(Run{partition_table::gpt::PRIMARY_LBA * block_sectors_, gpt_header(true, crc)});
	result.push_back(Run{(disk_blocks_ - 1 - gpt_array_blocks()) * block_sectors_, array});
	result.push_back(Run{(disk_blocks_ - 1) * block_sectors_, gpt_header(false, crc)});
	result.push_back(Run{0, sector0});
	return result;
}

std::vector<Editor::Range> Editor::written() const
{
	std::vector<Range> result;
	for (const auto &run : runs()) {
		const std::uint64_t sectors = run.bytes.size() / detail::SECTOR;
		if (run.first_sector == 0) {	// sector 0: its boot code is kept
			if (sectors > 1) {
				result.push_back(Range{1, sectors - 1});
			}
			continue;
		}
		result.push_back(Range{run.first_sector, sectors});
	}
	return result;
}

bool Editor::leaves_alone(const std::uint64_t first, const std::uint64_t sectors) const
{
	for (const auto &range : written()) {
		if (detail::overlaps(first, sectors, range.first, range.sectors)) {
			return false;
		}
	}
	const auto now = partitions();
	for (const auto &partition : loaded_) {
		if (detail::overlaps(first, sectors, partition.first_sector, partition.sectors) && !detail::has_same(now, partition)) {
			return false;
		}
	}
	for (const auto &partition : now) {
		if (detail::overlaps(first, sectors, partition.first_sector, partition.sectors)
			&& !detail::has_same(loaded_, partition)) {
			return false;
		}
	}
	return true;
}

} // namespace qos::storage::partition_editor
