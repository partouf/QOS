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
// (the boot sector) is refused. Every write is on the medium within about
// a second: the module flushes a disk (as flush() does) a second after its
// first unflushed write, and at once when its cache is full of unwritten
// sectors. Refused, as write_boot and flush are, when QOS was booted
// from a disk in memory (memdisk): the machine's disks are then only read,
// unless allow_writes() was called for the disk. Modules only.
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

// What a disk says about itself: ata::report(disk, kind, out) -> how many
// bytes were copied into out (at least REPORT_SIZE bytes; 0 if the disk
// didn't answer, or can't be asked: so far only AHCI disks can):
//   - IDENTIFY: IDENTIFY DEVICE's 512 bytes (256 words: model, serial,
//     firmware revision, features);
//   - SMART_DATA, SMART_THRESHOLDS: SMART READ DATA / READ THRESHOLDS,
//     512 bytes each (the attribute table: 30 entries of 12 bytes from
//     byte 2, the thresholds alike);
//   - SMART_STATUS: SMART RETURN STATUS, one byte: SMART_PASSED or
//     SMART_EXCEEDED (a threshold exceeded: the disk expects to fail).
// Only reads; open to every program (bin/smartctl).
enum class Report : std::uint32_t {
	IDENTIFY = 0,
	SMART_DATA = 1,
	SMART_THRESHOLDS = 2,
	SMART_STATUS = 3,
};
constexpr std::uint32_t REPORT_SIZE = 512;
constexpr std::uint8_t SMART_PASSED = 0;
constexpr std::uint8_t SMART_EXCEEDED = 1;
[[nodiscard]] std::uint32_t report(Disk disk, Report kind, std::span<std::byte> out);

// ata::allow_writes(disk) -> whether disk may be written from now on:
// lifts, for that disk only and until the machine restarts, the rule that
// a QOS booted from a disk in memory (memdisk) only reads the machine's
// disks (an installer on a CD: sbin/installer, tools/make_survey_disk.sh).
// Prints a line saying so, with the calling program. True too if the disk
// could be written already; false if there is no such disk. Daemons and
// up (groups 0-2).
[[nodiscard]] bool allow_writes(Disk disk);

// The last disk commands sent (AHCI only), for finding out afterwards what
// changed a disk: ata::history(out) -> how many CommandRecords were copied
// into out (whole records, oldest first; at most HISTORY_SIZE are kept).
// Daemons and up (groups 0-2: probed).
constexpr std::uint32_t HISTORY_SIZE = 1024;
enum class CommandResult : std::uint8_t {
	DONE = 0,
	DEVICE_ERROR = 1,	// the device reported an error (then the port is restarted)
	TIMED_OUT = 2,		// not finished in time (then the port is restarted)
	NOT_READY = 3,		// the device stayed busy before the command: not sent
};
struct CommandRecord {
	std::uint32_t milliseconds;	// uptime::milliseconds() when it ended
	std::uint32_t program;		// programs::current() of the caller
	std::uint32_t lba;		// low 32 bits, as asked
	std::uint16_t count;		// sectors, as asked
	std::uint8_t command;		// the ATA command asked (0x25 READ DMA EXT, 0x35 WRITE DMA EXT, 0xEA FLUSH CACHE EXT, 0xEC IDENTIFY)
	CommandResult result;
	std::uint32_t data;		// the first 4 bytes it carried, little-endian (0 without data)
	// The port's registers: PxCI just before the command was issued (0
	// expected), the rest when it ended
	std::uint32_t issued_before;
	std::uint32_t task_file;	// PxTFD
	std::uint32_t interrupt_status;	// PxIS
	std::uint32_t sata_error;	// PxSERR
	std::uint32_t active;		// PxSACT
	std::uint32_t bytes_transferred;	// the command header's PRDBC, set by the controller
	// The command table as it was when the command ended (what the
	// controller read): its command, LBA (low 32 bits) and count, and
	// whether it, its PRDT and the command header still were what the
	// driver wrote (TABLE_* bits)
	std::uint32_t table_lba;
	std::uint16_t table_count;
	std::uint8_t table_command;
	std::uint8_t table_matches;
	// The device's last Register FIS (D2H) in the receive area
	std::uint8_t device_status;
	std::uint8_t device_error;
	std::uint16_t device_count;
	std::uint32_t device_lba;	// low 32 bits
	std::uint32_t reserved;
};
static_assert(sizeof(CommandRecord) == 64);
constexpr std::uint8_t TABLE_FIS_SAME = 1u << 0;
constexpr std::uint8_t TABLE_PRDT_SAME = 1u << 1;
constexpr std::uint8_t TABLE_HEADER_SAME = 1u << 2;
std::uint32_t history(std::span<char> out);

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

} // namespace ata
