#pragma once

// The interface of the ring 0 module ata (Src/modules/ata/): ATA hard
// disks, on IDE (the legacy ports, PIO mode with polling:
// qos::storage::AtaDisk, qos/storage/ata_disk.h) or as SATA disks on AHCI
// controllers (DMA, polled). Plain C++: it needs nothing from QOS.
//
// Disks are numbered 0 to DISKS - 1: 0-3 are the IDE positions (primary
// master, primary slave, secondary master, secondary slave), 4 and up the
// AHCI disks in the order found (controllers as pci lists them, then port
// by port). A number without a disk has 0 sectors. The module looks for
// all of them when it loads.
//
// The module keeps a cache of sectors (32 of them): read() of one sector
// (a file system's tables) usually comes from memory, and write() is done
// in the sense that every later read() sees it, but it is only certainly
// on the medium after flush(). Writes reach the disk in the order they
// were made.
//
// read(), write() and flush() give raw access to every sector, so they are for
// modules and the kernel only (MODULES_ONLY): programs can't import them.
// The fs module reads files through them.

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace ata {

constexpr std::uint32_t DISKS = 16;

// A disk, by its number 0 .. DISKS - 1 (static_cast<ata::Disk>(n)); the
// exports take it so a disk can't be mistaken for a sector or a count
enum class Disk : std::uint32_t {};
constexpr std::uint32_t FIRST_AHCI_DISK = 4;

// The module's event topic (qos/modules/events.h), for modules only: after
// every write, an event with key = the disk, data[0] = the first sector,
// data[1] = how many, kind SECTORS_WRITTEN. A MERGE topic: the same write
// twice in a row arrives once. Published once the data is in the cache
// (what readers see), not when it is on the medium. Find it with
// events::find_topic(ata::TOPIC).
constexpr std::string_view TOPIC = "ata.sectors";
constexpr std::uint32_t SECTORS_WRITTEN = 1;

// ata::sectors(disk) -> the disk's size in 512-byte sectors, at most
// 0xFFFFFFFF (what read and write reach; Table::disk_sectors is the whole
// size); 0 if there is no disk with that number
std::uint32_t sectors(Disk disk);

// ata::model(disk, name) -> the length of the disk's model name, written
// into name (cut off if it is too small); 0 if there is no ATA disk
std::uint32_t model(Disk disk, std::span<char> name);

// ata::read(disk, lba, count, buffer) -> whether count sectors from sector
// lba were read into buffer (at least count * 512 bytes). Modules only.
[[nodiscard]] bool read(Disk disk, std::uint32_t lba, std::uint32_t count, std::span<std::byte> buffer);

// ata::write(disk, lba, count, data) -> whether count sectors from data (at
// least count * 512 bytes) were written from sector lba on: one sector into
// the cache (the disk gets it later), more straight to the disk. Sector 0
// (the boot sector) is refused. Modules only.
[[nodiscard]] bool write(Disk disk, std::uint32_t lba, std::uint32_t count, std::span<const std::byte> data);

// ata::write_boot(disk, data) -> whether the 512 bytes of data were
// written to sector 0 (the boot code, the disk signature, the partition
// table) and flushed. A stopgap for writing a partition table over the network
// (probe::disk_write_boot, tools/probe.py --data-partition), until QOS
// is updated per partition (Docs/PartitionedDisk.md): write() refuses
// sector 0. The partitions found at the start stay as they were until the
// machine restarts. Modules only.
[[nodiscard]] bool write_boot(Disk disk, std::span<const std::byte> data);

// ata::flush(disk) -> whether everything written to the disk so far is on
// the medium: the cached sectors written back, in order, then the disk's
// own cache flushed. Modules only.
[[nodiscard]] bool flush(Disk disk);

// Partitions. The module reads every disk's partition table when it loads
// (a table changed later is seen at the next boot): MBR, its logical
// partitions included, or GPT (Docs/Partitions.md). A disk without a
// usable table has SCHEME_NONE and no partitions. Partitions are numbered
// by index, 0 to Table::count - 1, in table order; Partition::number is the
// usual one (MBR 1-4, logical from 5; GPT the entry, from 1).

// Table::scheme: what kind of partition table the disk has
enum class Scheme : std::uint32_t {
	NONE = 0,	// none: the disk as a whole
	MBR = 1,
	GPT = 2,
};

// Table::flags: what was wrong or unusual about the table (the partitions
// listed are usable)
constexpr std::uint32_t GPT_FROM_BACKUP = 1u << 0;	// the primary GPT is bad: the backup's entries
constexpr std::uint32_t GPT_BACKUP_BAD = 1u << 1;	// the primary is good, the backup missing or bad
constexpr std::uint32_t GPT_INVALID = 1u << 2;	// a protective MBR, but neither GPT is valid
constexpr std::uint32_t HYBRID_MBR = 1u << 3;	// MBR entries next to the protective one (the GPT counts)
constexpr std::uint32_t ENTRIES_SKIPPED = 1u << 4;	// entries outside the disk or overlapping others
constexpr std::uint32_t EBR_CHAIN_BROKEN = 1u << 5;	// the logical partitions' chain ends early
constexpr std::uint32_t TRUNCATED = 1u << 6;	// more than the module keeps (128)

// Partition::flags
constexpr std::uint8_t PARTITION_ACTIVE = 1u << 0;	// MBR status 0x80
constexpr std::uint8_t PARTITION_LOGICAL = 1u << 1;	// in an MBR's extended partition

// The same layout in 32- and 64-bit code
struct Table {
	Scheme scheme;
	std::uint32_t count;
	std::uint32_t flags;
	std::uint32_t disk_signature;	// MBR (offset 0x1B8)
	std::uint64_t disk_sectors;	// the whole disk (sectors() gives what commands reach: 32 bits)
	std::uint8_t disk_guid[16];	// GPT, as on disk (format_guid)
};
static_assert(sizeof(Table) == 40);

struct Partition {
	std::uint64_t first_sector;	// on the disk
	std::uint64_t sectors;
	std::uint64_t attributes;	// GPT
	std::uint8_t type_guid[16];	// GPT, as on disk
	std::uint8_t unique_guid[16];	// GPT
	std::uint32_t number;
	std::uint8_t mbr_type;	// MBR (0x0C FAT32, 0x83 Linux, ...); 0 on GPT
	std::uint8_t flags;	// PARTITION_ACTIVE, PARTITION_LOGICAL
	std::uint8_t name_length;
	std::uint8_t reserved;
	char name[36];	// GPT, ASCII (other characters '?'), not terminated
	std::uint8_t padding[4];
};
static_assert(sizeof(Partition) == 104);

// ata::table(disk, out) -> fills a Table (out exactly sizeof(Table)
// bytes); false if there is no disk with that number. Call the overload.
[[nodiscard]] bool table(Disk disk, std::span<char> out);
[[nodiscard]] inline bool table(const Disk disk, Table &table)
{
	return ata::table(disk, std::span<char>{reinterpret_cast<char *>(&table), sizeof(table)});
}

// ata::partition(disk, index, out) -> fills a Partition (out exactly
// sizeof(Partition) bytes); false past the last. Call the overload.
[[nodiscard]] bool partition(Disk disk, std::uint32_t index, std::span<char> out);
[[nodiscard]] inline bool partition(const Disk disk, const std::uint32_t index, Partition &partition)
{
	return ata::partition(disk, index,
		std::span<char>{reinterpret_cast<char *>(&partition), sizeof(partition)});
}

// ata::read_partition(disk, index, lba, count, buffer) -> as read(), with
// lba counted from the partition's first sector (64 bits: a partition may
// be bigger than 2TB); false if any of the sectors lies past its end.
// Modules only. Exported with lba in two halves (export arguments are at
// most 32 bits): call the overload.
[[nodiscard]] bool read_partition(Disk disk, std::uint32_t index, std::uint32_t lba_low, std::uint32_t lba_high,
	std::uint32_t count, std::span<std::byte> buffer);
[[nodiscard]] inline bool read_partition(const Disk disk, const std::uint32_t index, const std::uint64_t lba,
	const std::uint32_t count, const std::span<std::byte> buffer)
{
	return ata::read_partition(disk, index, static_cast<std::uint32_t>(lba), static_cast<std::uint32_t>(lba >> 32),
		count, buffer);
}

// ata::write_partition(disk, index, lba, count, data) -> as write(), within
// the partition likewise; flush(disk) puts it on the medium. Modules only.
// Call the overload.
[[nodiscard]] bool write_partition(Disk disk, std::uint32_t index, std::uint32_t lba_low, std::uint32_t lba_high,
	std::uint32_t count, std::span<const std::byte> data);
[[nodiscard]] inline bool write_partition(const Disk disk, const std::uint32_t index, const std::uint64_t lba,
	const std::uint32_t count, const std::span<const std::byte> data)
{
	return ata::write_partition(disk, index, static_cast<std::uint32_t>(lba), static_cast<std::uint32_t>(lba >> 32),
		count, data);
}

// A GUID as stored on disk (mixed endian: the first three groups little
// endian) as text, 36 characters: "C12A7328-F81F-11D2-BA4B-00A0C93EC93B"
constexpr void format_guid(const std::uint8_t (&guid)[16], char (&text)[36])
{
	constexpr char DIGITS[] = "0123456789ABCDEF";
	constexpr std::uint8_t ORDER[16] = {3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15};
	std::uint32_t at = 0;
	for (std::uint32_t i = 0; i < 16; ++i) {
		if (i == 4 || i == 6 || i == 8 || i == 10) {
			text[at++] = '-';
		}
		const auto byte = guid[ORDER[i]];
		text[at++] = DIGITS[byte >> 4];
		text[at++] = DIGITS[byte & 0xF];
	}
}

} // namespace ata
