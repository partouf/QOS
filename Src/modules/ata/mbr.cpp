// MBR partitions (see partition_formats.h): the four entries of sector 0,
// numbered 1-4 by their place, and the logical partitions in an extended
// partition, numbered from 5 on in chain order (as Linux does). The
// extended partition itself is a container, not listed.
//
// An extended partition starts with an EBR, an MBR-like sector of which
// two entries count: the first is a logical partition, its start relative
// to this EBR; the second points to the next EBR, its start relative to
// the extended partition's first sector. The chain ends at a second entry
// that is empty.
#include "partition_formats.h"

namespace qos::storage::partition_table::mbr::detail {

constexpr std::uint32_t ENTRY_SIZE = 16;
constexpr std::uint32_t FIRST_LOGICAL = 5;
constexpr std::uint32_t MAX_EBRS = 128;	// a chain longer than this is taken for a loop

bool is_extended(const std::uint8_t type)
{
	return type == 0x05 || type == 0x0F || type == 0x85;	// CHS, LBA, Linux
}

Partition partition_of(const Entry &entry, const std::uint64_t first_sector, const std::uint32_t number)
{
	Partition partition{};
	partition.first_sector = first_sector;
	partition.sectors = entry.sectors;
	partition.number = number;
	partition.mbr_type = entry.type;
	partition.flags = entry.status == 0x80 ? ACTIVE : 0;
	return partition;
}

// The logical partitions of the extended partition entry describes
void read_logical(SectorReader &reader, const Entry &extended, Collector &collector, std::uint32_t &number)
{
	const std::uint64_t first = extended.first_sector;
	const std::uint64_t last = first + extended.sectors - 1;	// its sectors, inclusive
	std::uint64_t ebr = first;
	std::uint8_t sector[SECTOR_SIZE];
	for (std::uint32_t i = 0; i < MAX_EBRS; ++i) {
		if (ebr > last || ebr >= reader.sectors() || !reader.read(ebr, sector)
			|| !has_boot_signature(sector)) {
			collector.flag(EBR_CHAIN_BROKEN);
			return;
		}
		Entry entries[ENTRIES];
		read_entries(sector, entries);
		if (entries[0].is_used()) {
			auto logical = partition_of(entries[0], ebr + entries[0].first_sector, number++);
			logical.flags |= LOGICAL;
			collector.add(logical, first, last);	// within its extended partition
		}
		if (!entries[1].is_used()) {
			return;	// the last EBR
		}
		const auto next = first + entries[1].first_sector;
		if (next <= ebr) {
			collector.flag(EBR_CHAIN_BROKEN);	// backwards: a loop, or a table we won't trust
			return;
		}
		ebr = next;
	}
	collector.flag(EBR_CHAIN_BROKEN);
}

} // namespace qos::storage::partition_table::mbr::detail

namespace qos::storage::partition_table::mbr {

void read_entries(const std::uint8_t *sector, Entry (&entries)[ENTRIES])
{
	for (std::uint32_t i = 0; i < ENTRIES; ++i) {
		const auto *at = sector + ENTRIES_OFFSET + i * detail::ENTRY_SIZE;
		entries[i] = Entry{.status = at[0x00], .type = at[0x04], .first_sector = read_32(at + 0x08),
			.sectors = read_32(at + 0x0C)};
	}
}

bool read(SectorReader &reader, const std::uint8_t *sector0, Collector &collector)
{
	Entry entries[ENTRIES];
	read_entries(sector0, entries);
	const std::uint64_t last = reader.sectors() - 1;
	bool has_used = false;
	std::uint32_t logical_number = detail::FIRST_LOGICAL;
	for (std::uint32_t i = 0; i < ENTRIES; ++i) {
		const auto &entry = entries[i];
		if (!entry.is_used()) {
			continue;
		}
		has_used = true;
		if (detail::is_extended(entry.type)) {
			if (entry.first_sector == 0 || std::uint64_t{entry.first_sector} + entry.sectors - 1 > last) {
				collector.flag(ENTRIES_SKIPPED);
				continue;
			}
			detail::read_logical(reader, entry, collector, logical_number);
			continue;
		}
		collector.add(detail::partition_of(entry, entry.first_sector, i + 1), 1, last);	// never sector 0
	}
	return has_used;
}

} // namespace qos::storage::partition_table::mbr
