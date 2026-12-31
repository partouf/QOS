#pragma once
// Inside the partition table reader (partition_table.h): what its three
// parts share, and the table editor (partition_editor.h) with them.
// partition_table.cpp decides which scheme a disk has, mbr.cpp reads MBRs
// and EBR chains, gpt.cpp reads GPTs.

#include "partition_table.h"

#include <cstdint>
#include <span>

namespace qos::storage::partition_table {

// The disk in the unit its table counts in: sector n is the start of block n
class BlockReader final : public SectorReader {
public:
	explicit BlockReader(SectorReader &disk) : disk_{disk} {}

	std::uint64_t sectors() const override { return disk_.sectors() / disk_.block_sectors(); }
	bool read(const std::uint64_t lba, std::uint8_t *sector) override { return read_within(lba, 0, sector); }
	std::uint32_t block_sectors() const override { return disk_.block_sectors(); }
	bool read_within(const std::uint64_t block, const std::uint64_t index, std::uint8_t *sector) override
	{
		return disk_.read(block * disk_.block_sectors() + index, sector);
	}

private:
	SectorReader &disk_;
};

// Little endian fields in a sector
std::uint16_t read_16(const std::uint8_t *at);
std::uint32_t read_32(const std::uint8_t *at);
std::uint64_t read_64(const std::uint8_t *at);

// 55 AA at offset 510
bool has_boot_signature(const std::uint8_t *sector);

// An MBR without partitions (55 AA, four empty entries, no file system
// from sector 0): read as no table, but the editor adds to it (the QOS
// boot disk's sector 0, a new MBR)
bool is_empty_mbr(const std::uint8_t *sector0);

// Takes the partitions a table describes into the caller's room: only
// those within [first, last] (the disk, or a GPT's usable area) that
// overlap none taken before; the others set ENTRIES_SKIPPED, those that
// don't fit TRUNCATED
class Collector {
public:
	explicit Collector(std::span<Partition> out) : out_{out} {}

	void add(const Partition &partition, std::uint64_t first, std::uint64_t last);
	// Back to none (a GPT whose array turned out bad), with the flags
	// about entries (ENTRIES_SKIPPED, TRUNCATED); the others stay
	void clear();

	std::uint32_t count() const { return count_; }
	std::uint32_t flags() const { return flags_; }
	void flag(std::uint32_t flags) { flags_ |= flags; }

private:
	std::span<Partition> out_;
	std::uint32_t count_ = 0;
	std::uint32_t flags_ = 0;
};

namespace mbr {

constexpr std::uint32_t ENTRIES = 4;
constexpr std::uint32_t ENTRIES_OFFSET = 0x1BE;
constexpr std::uint32_t ENTRY_SIZE = 16;
constexpr std::uint32_t SIGNATURE_OFFSET = 0x1B8;	// the disk signature
constexpr std::uint8_t TYPE_GPT_PROTECTIVE = 0xEE;
constexpr std::uint8_t STATUS_ACTIVE = 0x80;

// An extended partition: a container of logical ones (CHS, LBA, Linux)
bool is_extended(std::uint8_t type);

struct Entry {
	std::uint8_t status;
	std::uint8_t type;
	std::uint32_t first_sector;
	std::uint32_t sectors;
	bool is_used() const { return type != 0 && sectors != 0; }
};

// The four entries of an MBR or EBR sector
void read_entries(const std::uint8_t *sector, Entry (&entries)[ENTRIES]);

// The partitions of an MBR (sector 0, already read and with 55 AA), the
// logical ones in its extended partition included; false if it has no
// used entry
bool read(SectorReader &reader, const std::uint8_t *sector0, Collector &collector);

} // namespace mbr

namespace gpt {

constexpr std::uint8_t SIGNATURE[8] = {'E', 'F', 'I', ' ', 'P', 'A', 'R', 'T'};
constexpr std::uint32_t MIN_HEADER_SIZE = 92;
constexpr std::uint32_t HEADER_CRC_OFFSET = 0x10;
constexpr std::uint32_t ENTRY_NAME_OFFSET = 0x38;
constexpr std::uint64_t PRIMARY_LBA = 1;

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

// The header in sector lba, if it is a valid GPT header (its CRC right)
// that says it is there; its entry array isn't checked
bool read_header(SectorReader &reader, std::uint64_t lba, Header &header);
// The sectors the header's entry array takes
std::uint64_t array_sectors(const Header &header);
// The entry (index from 0) as a Partition
Partition partition_of(const std::uint8_t *entry, std::uint32_t index);
// A zero type GUID
bool is_unused(const std::uint8_t *entry);

// The partitions of a GPT (the primary, else the backup), and the disk's
// GUID into disk_guid; false if neither is valid
bool read(SectorReader &reader, Collector &collector, std::uint8_t (&disk_guid)[16]);

} // namespace gpt

} // namespace qos::storage::partition_table
