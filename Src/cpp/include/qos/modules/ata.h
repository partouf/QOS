#pragma once

// The interface of the ring 0 module ata (Src/modules/ata/): ATA hard
// disks, on IDE (the legacy ports, PIO mode with polling:
// qos::storage::AtaDisk, qos/storage/ata_disk.h) or as SATA disks on AHCI
// controllers (DMA, polled). Plain C++: it needs nothing from QOS.
//
// Disks are numbered 0 to DISKS - 1: 0-3 are the IDE positions (primary
// master, primary slave, secondary master, secondary slave), 4 and up the
// AHCI disks in the order found (controllers as pci lists them, then port
// by port), then the ones other modules drive (add_disk: NVMe). A number without a disk has 0 sectors. The module looks for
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

// The module's event topic (qos/modules/events.h), for modules only, key =
// the disk:
//   - SECTORS_WRITTEN after every write: data[0] = the first sector,
//     data[1] = how many. Published once the data is in the cache (what
//     readers see), not when it is on the medium.
//   - TABLE_CHANGED after the disk's partition table was written (the
//     table exports below, write_boot) and read again: table() and
//     partition() already give the new one.
//   - VOLUME_WRITTEN when a program finished writing a partition
//     (finish_volume: a new file system, mkfs): data[0] = its first
//     sector, data[1] = its sectors; on the medium by then.
// A MERGE topic: the same event twice in a row arrives once. Find it with
// events::find_topic(ata::TOPIC).
constexpr std::string_view TOPIC = "ata.sectors";
constexpr std::uint32_t SECTORS_WRITTEN = 1;
constexpr std::uint32_t TABLE_CHANGED = 2;
constexpr std::uint32_t VOLUME_WRITTEN = 3;

// ata::sectors(disk) -> the disk's size in 512-byte sectors, at most
// 0xFFFFFFFF (what read and write reach; Table::disk_sectors is the whole
// size); 0 if there is no disk with that number
std::uint32_t sectors(Disk disk);

// ata::block_sectors(disk) -> the sectors in one of the disk's own blocks:
// 1, or 8 with 4096-byte ones; 0 if there is no disk. Everything here still
// counts in 512-byte sectors, but partitions are whole blocks.
std::uint32_t block_sectors(Disk disk);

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
// sector 0. The table is read again (TABLE_CHANGED). Modules only.
[[nodiscard]] bool write_boot(Disk disk, std::span<const std::byte> data);

// ata::flush(disk) -> whether everything written to the disk so far is on
// the medium: the cached sectors written back, in order, then the disk's
// own cache flushed. Modules only.
[[nodiscard]] bool flush(Disk disk);

// What a disk says about itself: ata::report(disk, kind, out) -> how many
// bytes were copied into out (at least REPORT_SIZE bytes; 0 if the disk
// didn't answer, or doesn't have it: IDE disks have none, AHCI disks all
// but the last, NVMe disks only that):
//   - IDENTIFY: IDENTIFY DEVICE's 512 bytes (256 words: model, serial,
//     firmware revision, features);
//   - SMART_DATA, SMART_THRESHOLDS: SMART READ DATA / READ THRESHOLDS,
//     512 bytes each (the attribute table: 30 entries of 12 bytes from
//     byte 2, the thresholds alike);
//   - SMART_STATUS: SMART RETURN STATUS, one byte: SMART_PASSED or
//     SMART_EXCEEDED (a threshold exceeded: the disk expects to fail);
//   - NVME_HEALTH: the SMART / Health Information log, 512 bytes.
// Only reads; open to every program (bin/smartctl).
enum class Report : std::uint32_t {
	IDENTIFY = 0,
	SMART_DATA = 1,
	SMART_THRESHOLDS = 2,
	SMART_STATUS = 3,
	NVME_HEALTH = 4,
};
constexpr std::uint32_t REPORT_SIZE = 512;
constexpr std::uint8_t SMART_PASSED = 0;
constexpr std::uint8_t SMART_EXCEEDED = 1;
[[nodiscard]] std::uint32_t report(Disk disk, Report kind, std::span<std::byte> out);

// A disk another module drives, for add_disk. context goes to each
// function; they are called one at a time, on any processor.
struct AddedDisk {
	std::uint64_t sectors;	// of 512 bytes
	std::uint32_t block_sectors;	// its own blocks in those: 1, or 8 with 4096-byte ones
	std::uintptr_t context;
	bool (*read)(std::uintptr_t context, std::uint64_t sector, std::uint32_t count, void *out);
	bool (*write)(std::uintptr_t context, std::uint64_t sector, std::uint32_t count, const void *data);	// nullptr: it is only read
	bool (*flush)(std::uintptr_t context);	// nullptr likewise
	std::uint32_t (*report)(std::uintptr_t context, Report kind, std::span<std::uint8_t, REPORT_SIZE> out);	// as report(); nullptr: none
	std::uint32_t model_length;
	char model[40];
};

// ata::add_disk(disk) -> whether it has a number now (disk exactly
// sizeof(AddedDisk) bytes): its partition table is read, and from then on
// it is a disk as the others, until the machine restarts. Modules only.
// Call the overload below.
[[nodiscard]] bool add_disk(std::span<const char> disk);

[[nodiscard]] inline bool add_disk(const AddedDisk &disk)
{
	return ata::add_disk(std::span<const char>{reinterpret_cast<const char *>(&disk), sizeof(disk)});
}

// ata::allow_writes(disk) -> whether disk may be written from now on:
// lifts, for that disk only and until the machine restarts, the rule that
// a QOS booted from a disk in memory (memdisk) only reads the machine's
// disks (an installer on a CD: sbin/installer, tools/make_survey_disk.sh).
// Prints a line saying so, with the calling program. True too if the disk
// could be written already; false if there is no such disk, or its driver
// only reads (AddedDisk). Daemons and
// up (clearances 0-2).
[[nodiscard]] bool allow_writes(Disk disk);

// The last disk commands sent (AHCI only), for finding out afterwards what
// changed a disk: ata::history(out) -> how many CommandRecords were copied
// into out (whole records, oldest first; at most HISTORY_SIZE are kept).
// Daemons and up (clearances 0-2: probed).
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

// What the sector cache did since boot, all disks together (Src/modules/ata/
// block_cache.h): ata::cache_counters(out) -> whether out, exactly
// sizeof(CacheCounters) bytes, got them. For measuring (data/test/fatbench):
// a count only goes up, and wraps at 2^32. Open to programs.
struct CacheCounters {
	std::uint32_t cached_reads;	// reads of 1 sector, which go through the cache
	std::uint32_t hits;		// of those, found there
	std::uint32_t misses;		// of those, read from the disk into a block
	std::uint32_t direct_reads;	// reads of more sectors, straight from the disk
	std::uint32_t direct_read_sectors;
	std::uint32_t cached_writes;	// writes of 1 sector, into a block
	std::uint32_t direct_writes;	// writes of more sectors, straight to the disk
	std::uint32_t direct_write_sectors;
	std::uint32_t write_backs;	// dirty blocks written to the disk
	std::uint32_t flushes;		// FLUSH CACHE commands (after a write-back)
	std::uint32_t full_flushes;	// of those, because the cache had no block to give
	std::uint32_t reserved;
};
static_assert(sizeof(CacheCounters) == 48);
bool cache_counters(std::span<char> out);
[[nodiscard]] inline bool cache_counters(CacheCounters &counters)
{
	return cache_counters(std::span<char>{reinterpret_cast<char *>(&counters), sizeof(counters)});
}

// Partitions. The module reads every disk's partition table when it loads,
// and again when it changed it (the exports for changing tables, below):
// MBR, its logical partitions included, or GPT (Docs/Partitions.md). A disk without a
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

// Changing partition tables (Docs/Partitions.md): MBR (its four primary
// entries; logical partitions are kept but can't be changed) and GPT
// (both copies written, with the protective MBR). Each call loads the
// disk's table, changes it, writes it, flushes the disk and reads it
// again: the change is in effect when the call returns (table(),
// partition(), TABLE_CHANGED on TOPIC). Partitions are named by their
// number (Partition::number), not their index. An MBR keeps its boot code
// (QOS's own boot sector) and disk signature; a GPT gets random GUIDs
// (the module randomness). For programs of clearances 0 to 3
// (programs::CLEARANCE_PRIVILEGED_USERS and up); a program of a higher clearance
// number that calls one is ended.
//
// Refused, with the Change saying why: a partition outside the disk or the
// table's usable area (an MBR reaches 2^32 sectors) or overlapping
// another; a change that would move, retype, remove or overlap the
// partition of the root's file system (fs::root), of a volume fs has
// mounted or the sectors of either (fs claims them:
// ata::claim), or write a table's own sectors over them (a GPT on QOS's
// disk: sector 0 is fine, its boot code is kept); a disk QOS reads only
// (booted from memdisk, without allow_writes()).
enum class Change : std::uint32_t {
	DONE = 0,
	NO_DISK = 1,
	READ_ONLY = 2,		// booted from memdisk, allow_writes() not called for the disk; or its driver only reads
	UNREADABLE = 3,		// the table's sectors couldn't be read
	WRITE_FAILED = 4,	// writing or flushing failed (the table may be half written)
	NO_TABLE = 5,		// none to change: create one first
	NO_SUCH_PARTITION = 6,
	OUT_OF_BOUNDS = 7,	// past the disk or the usable area, or empty
	OVERLAPS = 8,		// another partition
	NO_FREE_ENTRY = 9,	// an MBR's four entries, or a GPT's array, full
	LOGICAL = 10,		// a logical partition, or an extended one holding some
	BAD_TYPE = 11,		// MBR type 0, 0xEE or an extended type; a zero GPT type
	BAD_NAME = 12,		// a GPT name longer than 36 characters or not ASCII
	DISK_TOO_SMALL = 13,	// for a GPT
	HOLDS_ROOT = 14,	// it would change the root's file system or its partition
	MOUNTED = 15,		// it would change a mounted volume or its partition
	NO_RANDOMNESS = 16,	// no random GUID or signature to be had
	BAD_REQUEST = 17,	// a struct of the wrong size, Scheme::NONE
	NOT_WHOLE_BLOCKS = 18,	// a partition of a disk with larger blocks (block_sectors)
};

// ata::create_table(disk, scheme) -> a new empty table on disk (MBR or
// GPT) in place of the one there; an MBR replacing a GPT clears the GPT's
// headers. Refused if a partition of the old one holds the root or is
// mounted.
[[nodiscard]] Change create_table(Disk disk, Scheme scheme);

// A partition to add (add_partition): MBR fields or GPT fields, as the
// disk's table is
struct NewPartition {
	std::uint64_t first_sector;
	std::uint64_t sectors;
	std::uint8_t type_guid[16];	// GPT, as on disk (format_guid)
	std::uint8_t mbr_type;		// MBR
	std::uint8_t flags;		// PARTITION_ACTIVE: MBR status 0x80 (the others cleared), GPT attribute bit 2
	std::uint8_t name_length;	// GPT
	std::uint8_t reserved;
	char name[36];			// GPT, ASCII
};
static_assert(sizeof(NewPartition) == 72);

// ata::add_partition(disk, partition) -> partition added to disk's table
// (partition: exactly sizeof(NewPartition) bytes), in the first free entry
// (MBR 1-4, GPT the first unused). Call the overload.
[[nodiscard]] Change add_partition(Disk disk, std::span<const char> partition);
[[nodiscard]] inline Change add_partition(const Disk disk, const NewPartition &partition)
{
	return ata::add_partition(disk, std::span<const char>{reinterpret_cast<const char *>(&partition), sizeof(partition)});
}

// ata::drop_partition(disk, number) -> partition number taken out of the
// table (its sectors stay as they are)
[[nodiscard]] Change drop_partition(Disk disk, std::uint32_t number);

// A partition's type (set_type): type_guid on GPT, mbr_type on MBR
struct PartitionType {
	std::uint8_t type_guid[16];
	std::uint8_t mbr_type;
	std::uint8_t reserved[3];
};
static_assert(sizeof(PartitionType) == 20);

// ata::set_type(disk, number, type) -> partition number's type
// changed (type: exactly sizeof(PartitionType) bytes). Call the overload.
[[nodiscard]] Change set_type(Disk disk, std::uint32_t number, std::span<const char> type);
[[nodiscard]] inline Change set_type(const Disk disk, const std::uint32_t number, const PartitionType &type)
{
	return ata::set_type(disk, number, std::span<const char>{reinterpret_cast<const char *>(&type), sizeof(type)});
}

// ata::set_active(disk, number, is_active) -> partition number
// made active or not: on MBR status 0x80, and making one active clears the
// others; on GPT attribute bit 2 (legacy BIOS bootable), the others kept
[[nodiscard]] Change set_active(Disk disk, std::uint32_t number, bool is_active);

// Writing a new file system into a partition (sbin/mkfs): sectors lba.. of
// partition number, counted from its first sector, bounded by it.
// ata::write_volume(disk, number, lba, count, data) -> whether count
// sectors from data (at least count * 512 bytes) were written (as write():
// a sector into the cache, more straight to the disk). Refused for the
// root's partition, a mounted one, and as the table changes are for a disk
// QOS only reads. Clearances 0 to 3, as the table changes. Exported with lba
// in two halves: call the overload.
[[nodiscard]] Change write_volume(Disk disk, std::uint32_t number, std::uint32_t lba_low, std::uint32_t lba_high,
	std::uint32_t count, std::span<const std::byte> data);
[[nodiscard]] inline Change write_volume(const Disk disk, const std::uint32_t number, const std::uint64_t lba,
	const std::uint32_t count, const std::span<const std::byte> data)
{
	return ata::write_volume(disk, number, static_cast<std::uint32_t>(lba), static_cast<std::uint32_t>(lba >> 32),
		count, data);
}

// ata::finish_volume(disk, number) -> what was written to partition number
// put on the medium (the disk flushed) and VOLUME_WRITTEN published.
// Clearances 0 to 3.
[[nodiscard]] Change finish_volume(Disk disk, std::uint32_t number);

// What fs uses of a disk (ata::claim), so no table change or write_volume
// touches it
enum class Use : std::uint32_t {
	ROOT = 0,	// the root's file system
	MOUNTED = 1,	// a volume mounted (etc/mounts.conf, sbin/mount)
};

// ata::claim(disk, first_sector, sectors, use) -> whether sectors
// first_sector .. first_sector + sectors - 1 of disk are now claimed (until
// released, or the machine restarts). Modules only.
[[nodiscard]] bool claim(Disk disk, std::uint32_t first_sector, std::uint32_t sectors, Use use);

// ata::release(disk, first_sector, sectors) -> whether a claim of exactly
// these sectors was taken back (one, if the same range was claimed more
// than once): fs unmounting a volume. Modules only.
[[nodiscard]] bool release(Disk disk, std::uint32_t first_sector, std::uint32_t sectors);

// Raw sectors for an installer (sbin/installer on the install CD,
// tools/make_survey_disk.sh INSTALL=1): the whole of a disk, past every
// file system and every claim, sector 0 included, without the module
// probe (which release images don't have, Docs/Signing.md).
//
// Why they can be had: they work only while QOS runs from a disk in
// memory (memdisk: what a CD boots), and only on a disk that
// allow_writes() unlocked. Whoever boots QOS from a CD of their own
// already controls the machine and its disks; a QOS that runs from its
// own disk refuses every call (NOT_FROM_MEMORY), so nothing it runs can
// reach the sectors its files, keys and modules are in. On top of that,
// for programs of clearances 0 and 1 only (programs::CLEARANCE_MODULES and up: a
// program of a higher clearance number that calls one is ended), and the
// clearance check is QKernel's, at every call.
//
// The sectors go through the module's cache as every other read and
// write does, so a read gives the newest contents (what was written last,
// on the medium after raw_flush()), never an older copy.
enum class RawResult : std::uint32_t {
	DONE = 0,
	NO_DISK = 1,
	NOT_FROM_MEMORY = 2,	// QOS runs from its own disk: refused always
	NOT_ALLOWED = 3,	// allow_writes() wasn't called for the disk
	BAD_REQUEST = 4,	// not a whole number of sectors, none, or past the disk's end
	FAILED = 5,		// the disk refused or didn't answer
};

// ata::raw_read(disk, lba, out) -> out.size() / 512 sectors from lba read
// into out (out a whole number of sectors)
[[nodiscard]] RawResult raw_read(Disk disk, std::uint32_t lba, std::span<char> out);

// ata::raw_write(disk, lba, data) -> data.size() / 512 sectors written
// from lba on (data a whole number of sectors), as write() writes them.
// Sector 0 goes last, as write_boot() writes it: flushed, the partition
// table read again and TABLE_CHANGED published.
[[nodiscard]] RawResult raw_write(Disk disk, std::uint32_t lba, std::span<const char> data);

// ata::raw_flush(disk) -> everything written to disk so far on the medium,
// as flush()
[[nodiscard]] RawResult raw_flush(Disk disk);

// ata::flush_all() -> whether everything written to every disk so far is
// on the medium, as flush() does it for each disk that can be written
// (not those only read, from a disk in memory). For whoever is about to
// restart the machine (sbin/reboot, then acpi::restart): programs of clearances
// 0-3 (programs::CLEARANCE_PRIVILEGED_USERS and up).
[[nodiscard]] bool flush_all();

} // namespace ata
