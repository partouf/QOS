// Which partition table a disk has (see partition_table.h): sector 0
// decides.
//   - no 55 AA, or an entry whose status isn't 0x00 or 0x80: no table
//   - an entry of type 0xEE starting at sector 1 (a protective MBR): GPT
//     (other used entries next to it: a hybrid MBR, still GPT); if neither
//     GPT copy is valid, no table
//   - a file system starting at sector 0 (FAT by its BPB, NTFS, exFAT): no
//     table, their boot code lies where the entries would be
//   - else MBR, if an entry is used (an MBR with four empty entries, as
//     the QOS boot disk has, counts as no table)
// A real MBR wins over a stale GPT backup at the end of the disk: without
// the 0xEE entry nothing looks for a GPT.
#include "partition_formats.h"

#include <cstring>

namespace qos::storage::partition_table::detail {

bool is_valid_status(const std::uint8_t status)
{
	return status == 0x00 || status == 0x80;
}

bool is_power_of_two(const std::uint32_t value)
{
	return value != 0 && (value & (value - 1)) == 0;
}

// A file system's boot sector rather than an MBR: an x86 jump, then a FAT
// BIOS parameter block that makes sense, or NTFS's or exFAT's name
bool is_volume_boot_sector(const std::uint8_t *sector)
{
	const bool has_jump = (sector[0] == 0xEB && sector[2] == 0x90) || sector[0] == 0xE9;
	if (!has_jump) {
		return false;
	}
	if (std::memcmp(sector + 3, "NTFS    ", 8) == 0 || std::memcmp(sector + 3, "EXFAT   ", 8) == 0) {
		return true;
	}
	const auto bytes_per_sector = read_16(sector + 0x0B);
	const auto sectors_per_cluster = sector[0x0D];
	const auto reserved_sectors = read_16(sector + 0x0E);
	const auto fats = sector[0x10];
	const auto media = sector[0x15];
	return bytes_per_sector >= 512 && bytes_per_sector <= 4096 && is_power_of_two(bytes_per_sector)
		&& is_power_of_two(sectors_per_cluster) && reserved_sectors != 0 && (fats == 1 || fats == 2)
		&& (media == 0xF0 || media >= 0xF8);
}

bool is_protective(const mbr::Entry &entry)
{
	return entry.type == mbr::TYPE_GPT_PROTECTIVE && entry.first_sector == 1;
}

} // namespace qos::storage::partition_table::detail

namespace qos::storage::partition_table {

std::uint16_t read_16(const std::uint8_t *at)
{
	return static_cast<std::uint16_t>(at[0] | at[1] << 8);
}

std::uint32_t read_32(const std::uint8_t *at)
{
	return read_16(at) | static_cast<std::uint32_t>(read_16(at + 2)) << 16;
}

std::uint64_t read_64(const std::uint8_t *at)
{
	return read_32(at) | static_cast<std::uint64_t>(read_32(at + 4)) << 32;
}

bool has_boot_signature(const std::uint8_t *sector)
{
	return sector[510] == 0x55 && sector[511] == 0xAA;
}

void Collector::add(const Partition &partition, const std::uint64_t first, const std::uint64_t last)
{
	const auto end = partition.first_sector + partition.sectors;	// exclusive
	if (partition.sectors == 0 || partition.first_sector < first || end < partition.first_sector || end - 1 > last) {
		flags_ |= ENTRIES_SKIPPED;
		return;
	}
	for (std::uint32_t i = 0; i < count_; ++i) {
		const auto &taken = out_[i];
		if (partition.first_sector < taken.first_sector + taken.sectors && taken.first_sector < end) {
			flags_ |= ENTRIES_SKIPPED;
			return;
		}
	}
	if (count_ == out_.size()) {
		flags_ |= TRUNCATED;
		return;
	}
	out_[count_++] = partition;
}

void Collector::clear()
{
	count_ = 0;
	flags_ &= ~(ENTRIES_SKIPPED | TRUNCATED);
}

bool is_empty_mbr(const std::uint8_t *sector0)
{
	if (!has_boot_signature(sector0) || detail::is_volume_boot_sector(sector0)) {
		return false;
	}
	mbr::Entry entries[mbr::ENTRIES];
	mbr::read_entries(sector0, entries);
	for (const auto &entry : entries) {
		if (!detail::is_valid_status(entry.status) || entry.is_used()) {
			return false;
		}
	}
	return true;
}

Table read(SectorReader &disk, const std::span<Partition> out)
{
	BlockReader reader{disk};
	Table table{};
	std::uint8_t sector0[SECTOR_SIZE];
	if (reader.sectors() == 0 || !reader.read(0, sector0) || !has_boot_signature(sector0)) {
		return table;
	}
	mbr::Entry entries[mbr::ENTRIES];
	mbr::read_entries(sector0, entries);
	bool is_gpt = false;
	bool has_other_entries = false;
	for (const auto &entry : entries) {
		if (!detail::is_valid_status(entry.status)) {
			return table;
		}
		is_gpt = is_gpt || detail::is_protective(entry);
		has_other_entries = has_other_entries || (entry.is_used() && !detail::is_protective(entry));
	}

	Collector collector{out};
	if (is_gpt) {
		if (has_other_entries) {
			collector.flag(HYBRID_MBR);
		}
		if (gpt::read(reader, collector, table.disk_guid)) {
			table.scheme = Scheme::GPT;
		} else {
			collector.flag(GPT_INVALID);
		}
	} else if (!detail::is_volume_boot_sector(sector0) && mbr::read(reader, sector0, collector)) {
		table.scheme = Scheme::MBR;
		table.disk_signature = read_32(sector0 + 0x1B8);
	}
	table.count = table.scheme == Scheme::NONE ? 0 : collector.count();
	table.flags = collector.flags();
	for (auto &partition : out.first(table.count)) {
		partition.first_sector *= disk.block_sectors();
		partition.sectors *= disk.block_sectors();
	}
	return table;
}

} // namespace qos::storage::partition_table
