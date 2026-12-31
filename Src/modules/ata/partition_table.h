#pragma once
// Reading a disk's partition table: MBR (four primary entries, logical
// partitions in a chain of EBRs) or GPT (header and entry array with
// CRC-32s, a backup at the end of the disk). Read only: it never writes,
// so a damaged primary GPT is reported, not restored. Plain C++ (standard
// headers only): the module ata uses it, and tools/tests builds it for the
// host. The formats: Docs/references/MbrAndGpt.md; how QOS reads them:
// Docs/Partitions.md.
//
//   partition_table::Partition found[partition_table::MAX_PARTITIONS];
//   const auto table = partition_table::read(reader, found);
//   for (std::uint32_t i = 0; i < table.count; ++i) { found[i].first_sector ... }

#include <cstdint>
#include <span>

namespace qos::storage::partition_table {

constexpr std::uint32_t SECTOR_SIZE = 512;
constexpr std::uint32_t MAX_PARTITIONS = 128;	// a GPT's usual entry count

// Where the sectors come from: the module ata's cache, a file on the host.
// 64-bit: a GPT on a disk past 2TB describes it whole, even where the
// reader can't read (the module ata addresses 32-bit sector numbers).
class SectorReader {
public:
	virtual std::uint64_t sectors() const = 0;
	// Sector lba (512 bytes) into sector; false if it can't be read
	virtual bool read(std::uint64_t lba, std::uint8_t *sector) = 0;
	// The disk's own blocks, in sectors: tables count in those (8 on a
	// disk with 4096-byte ones)
	virtual std::uint32_t block_sectors() const { return 1; }
	// Sector index of block and the ones after it, for a reader whose
	// sectors are blocks
	virtual bool read_within(const std::uint64_t block, const std::uint64_t index, std::uint8_t *sector)
	{
		return read(block + index, sector);
	}

protected:
	~SectorReader() = default;
};

enum class Scheme : std::uint8_t {
	NONE,	// no table: no 55 AA, a file system from sector 0 on, no used entry, or invalid
	MBR,
	GPT,
};

// Table::flags: what was wrong or unusual (the partitions found are usable)
constexpr std::uint32_t GPT_FROM_BACKUP = 1u << 0;	// the primary GPT is bad: the backup's entries
constexpr std::uint32_t GPT_BACKUP_BAD = 1u << 1;	// the primary is good, the backup missing or bad
constexpr std::uint32_t GPT_INVALID = 1u << 2;	// a protective MBR, but neither GPT is valid
constexpr std::uint32_t HYBRID_MBR = 1u << 3;	// other MBR entries next to the 0xEE one (the GPT counts)
constexpr std::uint32_t ENTRIES_SKIPPED = 1u << 4;	// entries outside the disk or the usable area, or overlapping
constexpr std::uint32_t EBR_CHAIN_BROKEN = 1u << 5;	// an EBR without 55 AA, outside its extended partition, or a loop
constexpr std::uint32_t TRUNCATED = 1u << 6;	// more partitions than the caller's room

// Partition::flags
constexpr std::uint8_t ACTIVE = 1u << 0;	// MBR status 0x80
constexpr std::uint8_t LOGICAL = 1u << 1;	// in an extended partition (MBR)

constexpr std::uint32_t NAME_LENGTH = 36;	// a GPT name: UTF-16 code units

struct Partition {
	std::uint64_t first_sector;	// on the disk
	std::uint64_t sectors;
	std::uint64_t attributes;	// GPT
	std::uint8_t type_guid[16];	// GPT, as on disk (mixed endian)
	std::uint8_t unique_guid[16];	// GPT
	std::uint32_t number;	// MBR: 1-4 the entry, 5 and up logical; GPT: entry index + 1
	std::uint8_t mbr_type;	// MBR; 0 on GPT
	std::uint8_t flags;	// ACTIVE, LOGICAL
	std::uint8_t name_length;
	char name[NAME_LENGTH];	// GPT name in ASCII (other characters '?'), not terminated
};

struct Table {
	Scheme scheme;
	std::uint32_t count;	// partitions found (in out)
	std::uint32_t flags;
	std::uint32_t disk_signature;	// MBR, offset 0x1B8
	std::uint8_t disk_guid[16];	// GPT
};

// The partitions of the disk behind reader, in 512-byte sectors whatever the
// table counts in, in table order, as many as
// fit into out; a disk without a usable table gives Scheme::NONE and none
Table read(SectorReader &reader, std::span<Partition> out);

} // namespace qos::storage::partition_table
