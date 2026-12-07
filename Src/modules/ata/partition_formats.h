#pragma once
// Inside the partition table reader (partition_table.h): what its three
// parts share. partition_table.cpp decides which scheme a disk has,
// mbr.cpp reads MBRs and EBR chains, gpt.cpp reads GPTs.

#include "partition_table.h"

#include <cstdint>
#include <span>

namespace qos::storage::partition_table {

// Little endian fields in a sector
std::uint16_t read_16(const std::uint8_t *at);
std::uint32_t read_32(const std::uint8_t *at);
std::uint64_t read_64(const std::uint8_t *at);

// 55 AA at offset 510
bool has_boot_signature(const std::uint8_t *sector);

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
constexpr std::uint8_t TYPE_GPT_PROTECTIVE = 0xEE;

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

// The partitions of a GPT (the primary, else the backup), and the disk's
// GUID into disk_guid; false if neither is valid
bool read(SectorReader &reader, Collector &collector, std::uint8_t (&disk_guid)[16]);

} // namespace gpt

} // namespace qos::storage::partition_table
