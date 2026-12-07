// GPT partitions (see partition_formats.h; UEFI 2.10 chapter 5). The
// primary header (sector 1) and its entry array are used if both are
// valid, else the backup (the primary's AlternateLBA, or the last sector
// when the primary is unreadable); the backup is checked either way.
// Entries with a zero type GUID are unused; an entry outside
// FirstUsableLBA..LastUsableLBA or overlapping another is skipped (as
// EDK2 does).
#include "crc32.h"
#include "partition_formats.h"

#include <cstring>

namespace qos::storage::partition_table::gpt::detail {

constexpr std::uint8_t SIGNATURE[8] = {'E', 'F', 'I', ' ', 'P', 'A', 'R', 'T'};
constexpr std::uint32_t MIN_HEADER_SIZE = 92;
constexpr std::uint32_t HEADER_CRC_OFFSET = 0x10;
constexpr std::uint32_t MAX_ENTRIES = 1024;	// 128 is usual; more is taken for damage
constexpr std::uint32_t ENTRY_NAME_OFFSET = 0x38;

// What a valid header says
struct Header {
	std::uint64_t my_lba;
	std::uint64_t alternate_lba;
	std::uint64_t first_usable;
	std::uint64_t last_usable;
	std::uint64_t entries_lba;
	std::uint32_t entry_count;
	std::uint32_t entry_size;
	std::uint32_t entries_crc;
	std::uint8_t disk_guid[16];
};

bool is_valid_entry_size(const std::uint32_t size)
{
	return size == 128 || size == 256 || size == 512;	// 128 x 2^n, within one sector
}

std::uint64_t array_sectors(const Header &header)
{
	const std::uint64_t bytes = std::uint64_t{header.entry_count} * header.entry_size;
	return (bytes + SECTOR_SIZE - 1) / SECTOR_SIZE;
}

// The header in sector lba, if it is a valid GPT header that says it is there
bool read_header(SectorReader &reader, const std::uint64_t lba, Header &header)
{
	std::uint8_t sector[SECTOR_SIZE];
	if (lba == 0 || lba >= reader.sectors() || !reader.read(lba, sector)
		|| std::memcmp(sector, SIGNATURE, sizeof(SIGNATURE)) != 0) {
		return false;
	}
	const auto size = read_32(sector + 0x0C);
	if (size < MIN_HEADER_SIZE || size > SECTOR_SIZE) {
		return false;
	}
	const auto stored_crc = read_32(sector + HEADER_CRC_OFFSET);
	std::memset(sector + HEADER_CRC_OFFSET, 0, 4);	// computed with the field zeroed
	if (crc32::finish(crc32::update(crc32::START, sector, size)) != stored_crc) {
		return false;
	}
	header = Header{.my_lba = read_64(sector + 0x18), .alternate_lba = read_64(sector + 0x20),
		.first_usable = read_64(sector + 0x28), .last_usable = read_64(sector + 0x30),
		.entries_lba = read_64(sector + 0x48), .entry_count = read_32(sector + 0x50),
		.entry_size = read_32(sector + 0x54), .entries_crc = read_32(sector + 0x58), .disk_guid = {}};
	std::memcpy(header.disk_guid, sector + 0x38, sizeof(header.disk_guid));

	const auto disk_sectors = reader.sectors();
	return header.my_lba == lba && header.first_usable <= header.last_usable && header.last_usable < disk_sectors
		&& is_valid_entry_size(header.entry_size) && header.entry_count != 0 && header.entry_count <= MAX_ENTRIES
		&& header.entries_lba >= 2 && header.entries_lba + array_sectors(header) <= disk_sectors;
}

Partition partition_of(const std::uint8_t *entry, const std::uint32_t index)
{
	Partition partition{};
	std::memcpy(partition.type_guid, entry, sizeof(partition.type_guid));
	std::memcpy(partition.unique_guid, entry + 0x10, sizeof(partition.unique_guid));
	partition.first_sector = read_64(entry + 0x20);
	const auto last = read_64(entry + 0x28);	// inclusive
	partition.sectors = last >= partition.first_sector ? last - partition.first_sector + 1 : 0;
	partition.attributes = read_64(entry + 0x30);
	partition.number = index + 1;
	// The name: UTF-16LE, ended by a zero unless it fills all 36
	for (std::uint32_t i = 0; i < NAME_LENGTH; ++i) {
		const auto unit = read_16(entry + ENTRY_NAME_OFFSET + 2 * i);
		if (unit == 0) {
			break;
		}
		partition.name[partition.name_length++] = unit < 0x80 ? static_cast<char>(unit) : '?';
	}
	return partition;
}

bool is_unused(const std::uint8_t *entry)
{
	for (std::uint32_t i = 0; i < 16; ++i) {
		if (entry[i] != 0) {
			return false;
		}
	}
	return true;
}

// Whether the header's entry array has the CRC it claims; its used
// entries go into collector meanwhile (if there is one; emptied again if
// the CRC is wrong)
bool read_array(SectorReader &reader, const Header &header, Collector *collector)
{
	const std::uint64_t bytes = std::uint64_t{header.entry_count} * header.entry_size;
	const auto entries_per_sector = SECTOR_SIZE / header.entry_size;
	std::uint32_t crc = crc32::START;
	std::uint8_t sector[SECTOR_SIZE];
	std::uint32_t index = 0;
	for (std::uint64_t i = 0; i < array_sectors(header); ++i) {
		if (!reader.read(header.entries_lba + i, sector)) {
			if (collector != nullptr) {
				collector->clear();
			}
			return false;
		}
		const std::uint64_t left = bytes - i * SECTOR_SIZE;
		crc = crc32::update(crc, sector, left < SECTOR_SIZE ? static_cast<std::size_t>(left) : SECTOR_SIZE);
		for (std::uint32_t e = 0; e < entries_per_sector && index < header.entry_count; ++e, ++index) {
			const auto *entry = sector + e * header.entry_size;
			if (collector != nullptr && !is_unused(entry)) {
				collector->add(partition_of(entry, index), header.first_usable, header.last_usable);
			}
		}
	}
	const bool is_valid = crc32::finish(crc) == header.entries_crc;
	if (!is_valid && collector != nullptr) {
		collector->clear();
	}
	return is_valid;
}

} // namespace qos::storage::partition_table::gpt::detail

namespace qos::storage::partition_table::gpt {

bool read(SectorReader &reader, Collector &collector, std::uint8_t (&disk_guid)[16])
{
	namespace detail = gpt::detail;
	constexpr std::uint64_t PRIMARY_LBA = 1;
	detail::Header primary{};
	const bool is_primary_valid
		= detail::read_header(reader, PRIMARY_LBA, primary) && detail::read_array(reader, primary, &collector);

	const std::uint64_t backup_lba = is_primary_valid ? primary.alternate_lba : reader.sectors() - 1;
	detail::Header backup{};
	const bool is_backup_valid = detail::read_header(reader, backup_lba, backup)
		&& detail::read_array(reader, backup, is_primary_valid ? nullptr : &collector);

	if (is_primary_valid) {
		if (!is_backup_valid) {
			collector.flag(GPT_BACKUP_BAD);
		}
		std::memcpy(disk_guid, primary.disk_guid, sizeof(disk_guid));
		return true;
	}
	if (is_backup_valid) {
		collector.flag(GPT_FROM_BACKUP);
		std::memcpy(disk_guid, backup.disk_guid, sizeof(disk_guid));
		return true;
	}
	return false;
}

} // namespace qos::storage::partition_table::gpt
