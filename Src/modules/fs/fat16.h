#pragma once

// FAT16 in the module fs (Docs/Fat16.md): the on-disk structures, and a
// Volume that finds and checks one on a BlockDevice. Only in the module:
// stage 2 never reads FAT.
//
// All sector numbers in a Volume are the device's (the volume's first
// sector already added), all cluster numbers the FAT's (data from 2).

#include "qos/spinlock.h"
#include "qos/storage/block_device.h"

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace fs::fat16 {

constexpr std::uint32_t SECTOR_SIZE = 512;	// the only sector size taken

// The boot sector's BIOS Parameter Block with the FAT12/16 extension
// (sector 0 of the volume, from offset 0). Packed: several fields are
// not aligned.
struct [[gnu::packed]] BootSector {
	std::uint8_t jump[3];		// BS_jmpBoot: EB xx 90 or E9 xx xx
	char oem_name[8];		// BS_OEMName
	std::uint16_t bytes_per_sector;	// BPB_BytsPerSec
	std::uint8_t sectors_per_cluster;	// BPB_SecPerClus
	std::uint16_t reserved_sectors;	// BPB_RsvdSecCnt
	std::uint8_t fat_count;		// BPB_NumFATs
	std::uint16_t root_entries;	// BPB_RootEntCnt
	std::uint16_t total_sectors_16;	// BPB_TotSec16 (0: total_sectors_32)
	std::uint8_t media;		// BPB_Media
	std::uint16_t fat_sectors;	// BPB_FATSz16 (0 on FAT32)
	std::uint16_t sectors_per_track;	// BPB_SecPerTrk
	std::uint16_t heads;		// BPB_NumHeads
	std::uint32_t hidden_sectors;	// BPB_HiddSec
	std::uint32_t total_sectors_32;	// BPB_TotSec32
	std::uint8_t drive_number;	// BS_DrvNum
	std::uint8_t reserved;		// BS_Reserved1
	std::uint8_t boot_signature;	// BS_BootSig: 0x29 if the next three are there
	std::uint32_t volume_id;	// BS_VolID
	char volume_label[11];		// BS_VolLab
	char file_system_type[8];	// BS_FilSysType: informational only
};
static_assert(sizeof(BootSector) == 62);
static_assert(offsetof(BootSector, bytes_per_sector) == 11);
static_assert(offsetof(BootSector, root_entries) == 17);
static_assert(offsetof(BootSector, fat_sectors) == 22);
static_assert(offsetof(BootSector, total_sectors_32) == 32);
static_assert(offsetof(BootSector, boot_signature) == 38);
static_assert(offsetof(BootSector, volume_label) == 43);
static_assert(offsetof(BootSector, file_system_type) == 54);

constexpr std::uint32_t SIGNATURE_OFFSET = 510;	// 0x55 0xAA
constexpr std::uint8_t EXTENDED_BOOT_SIGNATURE = 0x29;

// The MBR's partition table: four entries from offset 446
struct [[gnu::packed]] PartitionEntry {
	std::uint8_t status;		// 0x80: bootable
	std::uint8_t chs_first[3];
	std::uint8_t type;
	std::uint8_t chs_last[3];
	std::uint32_t first_sector;	// LBA
	std::uint32_t sector_count;
};
static_assert(sizeof(PartitionEntry) == 16);

constexpr std::uint32_t PARTITION_TABLE_OFFSET = 446;
constexpr std::uint32_t PARTITION_COUNT = 4;
constexpr std::uint8_t PARTITION_FAT16_SMALL = 0x04;	// fewer than 65536 sectors
constexpr std::uint8_t PARTITION_FAT16 = 0x06;		// FAT16B
constexpr std::uint8_t PARTITION_FAT16_LBA = 0x0E;

// FAT16 entries
constexpr std::uint16_t CLUSTER_FREE = 0x0000;
constexpr std::uint16_t CLUSTER_BAD = 0xFFF7;
constexpr std::uint16_t CLUSTER_END_MIN = 0xFFF8;	// FFF8-FFFF end a chain
constexpr std::uint16_t CLUSTER_END = 0xFFFF;		// what is written
constexpr std::uint32_t FIRST_CLUSTER = 2;

// The cluster counts that make a volume FAT16 (the count decides, nothing else)
constexpr std::uint32_t FAT16_MIN_CLUSTERS = 4085;
constexpr std::uint32_t FAT16_MAX_CLUSTERS = 65524;

// A directory entry (32 bytes, aligned as it is)
struct DirEntry {
	char name[11];			// DIR_Name: 8 + 3, upper case, padded with spaces
	std::uint8_t attributes;	// DIR_Attr
	std::uint8_t case_flags;	// DIR_NTRes: LOWER_CASE_NAME, LOWER_CASE_EXTENSION
	std::uint8_t created_tenths;	// DIR_CrtTimeTenth
	std::uint16_t created_time;	// DIR_CrtTime
	std::uint16_t created_date;	// DIR_CrtDate
	std::uint16_t accessed_date;	// DIR_LstAccDate
	std::uint16_t first_cluster_high;	// DIR_FstClusHI: 0 on FAT16
	std::uint16_t written_time;	// DIR_WrtTime: hours 15-11, minutes 10-5, seconds / 2 4-0
	std::uint16_t written_date;	// DIR_WrtDate: year - 1980 15-9, month 8-5, day 4-0
	std::uint16_t first_cluster;	// DIR_FstClusLO: 0 for an empty file
	std::uint32_t size;		// DIR_FileSize: 0 for a directory
};
static_assert(sizeof(DirEntry) == 32);
static_assert(offsetof(DirEntry, attributes) == 11);
static_assert(offsetof(DirEntry, written_date) == 24);
static_assert(offsetof(DirEntry, first_cluster) == 26);
static_assert(offsetof(DirEntry, size) == 28);

constexpr std::uint32_t ENTRIES_PER_SECTOR = SECTOR_SIZE / sizeof(DirEntry);
constexpr std::uint16_t EARLIEST_DATE = (1 << 5) | 1;	// 1980-01-01: month 1, day 1

// DirEntry::attributes
constexpr std::uint8_t ATTR_READ_ONLY = 0x01;
constexpr std::uint8_t ATTR_HIDDEN = 0x02;
constexpr std::uint8_t ATTR_SYSTEM = 0x04;
constexpr std::uint8_t ATTR_VOLUME_ID = 0x08;
constexpr std::uint8_t ATTR_DIRECTORY = 0x10;
constexpr std::uint8_t ATTR_ARCHIVE = 0x20;
constexpr std::uint8_t ATTR_LONG_NAME = 0x0F;	// all of the first four: a LongNameEntry
constexpr std::uint8_t ATTR_LONG_NAME_MASK = 0x3F;

// DirEntry::case_flags (Windows NT, Linux, mtools)
constexpr std::uint8_t LOWER_CASE_NAME = 0x08;
constexpr std::uint8_t LOWER_CASE_EXTENSION = 0x10;

// DirEntry::name[0]
constexpr char NAME_END = 0x00;		// free, and every entry after it too
constexpr char NAME_DELETED = static_cast<char>(0xE5);
constexpr char NAME_KANJI_E5 = 0x05;	// stands for a first character 0xE5
constexpr char NAME_DOT = '.';		// "." and ".."

// A part of a long name (VFAT): DIR_Attr = ATTR_LONG_NAME, just before the
// DirEntry it belongs to, the last part first. 13 UCS-2 characters, after
// the last one 0x0000 and then 0xFFFF.
// The characters are UCS-2, little endian, kept as bytes: name1 isn't
// aligned.
struct LongNameEntry {
	std::uint8_t order;		// LDIR_Ord: part 1-20 (bits 0-4), LONG_NAME_LAST
	std::uint8_t name1[10];		// LDIR_Name1: characters 1-5
	std::uint8_t attributes;	// LDIR_Attr: ATTR_LONG_NAME
	std::uint8_t type;		// LDIR_Type: 0
	std::uint8_t checksum;		// LDIR_Chksum: short_name_checksum of the DirEntry's name
	std::uint8_t name2[12];		// LDIR_Name2: characters 6-11
	std::uint16_t first_cluster;	// LDIR_FstClusLO: 0
	std::uint8_t name3[4];		// LDIR_Name3: characters 12-13
};
static_assert(sizeof(LongNameEntry) == 32);
static_assert(offsetof(LongNameEntry, attributes) == 11);
static_assert(offsetof(LongNameEntry, checksum) == 13);
static_assert(offsetof(LongNameEntry, name2) == 14);
static_assert(offsetof(LongNameEntry, name3) == 28);

constexpr std::uint8_t LONG_NAME_LAST = 0x40;
constexpr std::uint8_t LONG_NAME_ORDER_MASK = 0x1F;
constexpr std::uint32_t LONG_NAME_CHARACTERS = 13;	// per entry
constexpr std::uint32_t LONG_NAME_MAX = 255;
constexpr std::uint32_t LONG_NAME_PARTS = 20;	// 20 * 13 covers 255

// The checksum a long name's parts carry: over the 11 bytes of the short
// name (DirEntry::name)
constexpr std::uint8_t short_name_checksum(const char *name)
{
	std::uint8_t sum = 0;
	for (std::uint32_t i = 0; i < 11; ++i) {
		sum = static_cast<std::uint8_t>(((sum & 1) << 7) + (sum >> 1) + static_cast<std::uint8_t>(name[i]));
	}
	return sum;
}
static_assert(short_name_checksum("ALONGF~1TXT") == 0x02);	// as mtools wrote it (tools/make_fat16.sh)

// Where everything of a volume is, from its boot sector
struct Layout {
	std::uint32_t first_sector;	// of the volume on the device
	std::uint32_t sector_count;	// of the volume
	std::uint32_t sectors_per_cluster;
	std::uint32_t fat_count;
	std::uint32_t fat_sectors;	// per copy
	std::uint32_t first_fat_sector;
	std::uint32_t root_entries;
	std::uint32_t first_root_sector;
	std::uint32_t root_sectors;
	std::uint32_t first_data_sector;
	std::uint32_t cluster_count;	// clusters 2 .. cluster_count + 1
	std::uint32_t volume_id;
	char label[11];			// padded with spaces; "NO NAME    " without one

	std::uint32_t cluster_bytes() const { return sectors_per_cluster * SECTOR_SIZE; }
	std::uint32_t last_cluster() const { return cluster_count + 1; }
	bool is_data_cluster(const std::uint32_t cluster) const
	{
		return cluster >= FIRST_CLUSTER && cluster <= last_cluster();
	}
	std::uint32_t first_sector_of(const std::uint32_t cluster) const
	{
		return first_data_sector + (cluster - FIRST_CLUSTER) * sectors_per_cluster;
	}
};

// Why a sector isn't a FAT16 boot sector (for the line fs prints)
enum class Refusal : std::uint8_t {
	NONE,
	NO_SIGNATURE,		// no 0x55 0xAA, or no jump: not a boot sector
	NOT_512_BYTES,
	BAD_FIELD,		// sectors per cluster, reserved sectors, FAT count, root entries, media, sizes
	NOT_FAT16,		// FAT12 or FAT32 by its cluster count
	PAST_THE_END,		// bigger than the disk or the partition
};

// Check sector as the boot sector of a volume at first_sector with at
// most available sectors; fills layout. Refusal::NONE if it is FAT16.
Refusal check_boot_sector(const std::uint8_t (&sector)[SECTOR_SIZE], std::uint32_t first_sector,
	std::uint32_t available, Layout &layout);

namespace detail {
class DirectoryCursor;	// fat16.cpp: walks a directory's slots
} // namespace detail

// A directory is named by its first cluster; ROOT is the fixed root
// directory (as ".." of a directory in the root says: cluster 0)
constexpr std::uint32_t ROOT = 0;

// An entry as fs shows it: the 8.3 entry and its name, the long name if it
// has a valid one, else the 8.3 name as "name.ext" (lower case where
// DirEntry::case_flags say so). Characters beyond ASCII show as '?'.
struct Found {
	DirEntry entry;
	char name[LONG_NAME_MAX];
	std::uint32_t name_length;
	std::uint32_t entry_sector;	// where entry is on the device (for a write)
	std::uint32_t entry_offset;	// in that sector
	// where the long name's parts are (for remove); 0 parts without one
	std::uint32_t part_count;
	std::uint32_t part_sectors[LONG_NAME_PARTS];
	std::uint16_t part_offsets[LONG_NAME_PARTS];

	std::string_view name_view() const { return std::string_view{name, name_length}; }
	bool is_directory() const { return (entry.attributes & ATTR_DIRECTORY) != 0; }
	std::uint32_t first_cluster() const { return entry.first_cluster; }
};

// A FAT16 volume on a device: the volume itself from sector 0, or the
// first FAT16 partition of an MBR there. After find() every operation
// works in buffers of its own on the stack, so several processors may read
// at once; writes go one at a time (write_lock_), and readers never wait:
// a write puts the data first, then the FAT entries (every copy), the
// directory entry's size last, so a reader sees the old size or the new
// one, and a write cut short leaves at most clusters taken beyond the
// file's size (a chain longer than the size, which fsck.fat trims) or
// owned by no file (lost clusters), never a size beyond the data.
class Volume {
public:
	// Look for one on device; false (and why in refusal) if there is none
	bool find(qos::storage::BlockDevice &device, Refusal &refusal);

	const Layout &layout() const { return layout_; }
	bool is_partition() const { return layout_.first_sector != 0; }
	std::string_view label() const;	// without the padding

	// The entry index of directory (ROOT or a directory's first cluster),
	// counting only what fs shows (not deleted entries, long name parts,
	// the volume label, "." and ".."); false past the last one, or if the
	// device fails or the directory's chain is broken
	bool entry(std::uint32_t directory, std::uint32_t index, Found &found);

	// What path names ("a/b/c", compared without regard to case, with the
	// long or the 8.3 name of each part); "" is the root, which has no
	// entry: then is_root is set and found is left alone
	bool lookup(std::string_view path, Found &found, bool &is_root);

	// Read up to count bytes of the file from offset into buffer; done says
	// how many (fewer at its end, 0 from there on). False if the device
	// fails or the chain is shorter than the size, broken or loops; nothing
	// outside [buffer, buffer + done) is written.
	bool read(const DirEntry &file, std::uint32_t offset, void *buffer, std::uint32_t count, std::uint32_t &done);

	// Write count bytes from data into the file at path from offset; done
	// says how many. offset may be at most the file's size (no holes);
	// writing past the size makes it grow, with free clusters as needed.
	// Fewer bytes (true, done < count) when the volume is full. False if
	// there is no such file, it is a directory, offset is past its size, or
	// the device fails (done then says how many bytes were written, and
	// the size covers them).
	bool write(std::string_view path, std::uint32_t offset, const void *data, std::uint32_t count,
		std::uint32_t &done);

	// A new empty file at path (its directory must exist). Only names that
	// fit 8.3, each part in one case ("new.txt", "NEW.TXT"; no long names
	// are written). False if the name doesn't fit, something by that name
	// exists, the directory doesn't, the root directory is full (it has a
	// fixed size; a subdirectory grows by a cluster) or the device fails.
	bool create(std::string_view path);

	// Delete the file at path (not a directory): its entry and long name
	// are marked deleted, then its clusters freed. False if there is no
	// such file or the device fails.
	bool remove(std::string_view path);

	// The file at from (not a directory) at to: a new name (8.3, as for
	// create), a new directory or both; its clusters stay. A file at to is
	// replaced: the new entry is written over its entry, then its clusters
	// are freed. The new entry is written before the old one (and its long
	// name) is marked deleted: cut short, both name the clusters. False if
	// there is no such file, to's name doesn't fit 8.3 or names a
	// directory, to's directory doesn't exist or has no free slot (the
	// root has a fixed size), or the device fails.
	bool rename(std::string_view from, std::string_view to);

	// The FAT's entry for cluster (first copy); false if the device fails
	bool next_cluster(std::uint32_t cluster, std::uint16_t &next);

private:
	// A free slot in directory (ROOT or a first cluster): a deleted one, or
	// from the end mark on; a full subdirectory gets a new cluster
	bool free_slot(std::uint32_t directory, std::uint32_t &sector, std::uint32_t &offset);
	bool write_slot(std::uint32_t sector, std::uint32_t offset, const DirEntry &entry);
	bool mark_deleted(std::uint32_t sector, std::uint32_t offset);
	// Its entry (unless keep_entry: it was written over) and long name
	// marked deleted. Under write_lock_.
	bool delete_entry(const Found &file, bool keep_entry = false);
	// Free the chain from cluster on. Under write_lock_.
	bool free_chain(std::uint32_t cluster);
	// Set cluster's entry in every copy of the FAT
	bool set_cluster(std::uint32_t cluster, std::uint16_t value);
	// A free cluster, searched from free_hint_ on (and around); 0 if the
	// volume is full. Under write_lock_; it stays free until set_cluster.
	bool find_free_cluster(std::uint32_t &cluster);
	// Write count bytes from data into cluster from in_cluster (whole
	// sectors straight from data, partial ones read, changed and written)
	bool write_in_cluster(std::uint32_t cluster, std::uint32_t in_cluster, const std::uint8_t *data,
		std::uint32_t count);
	// The directory entry's size and first cluster, in place
	bool update_entry(const Found &file, std::uint32_t size, std::uint16_t first_cluster);

	friend class detail::DirectoryCursor;

	qos::storage::BlockDevice *device_ = nullptr;
	Layout layout_{};
	qos::SpinLock write_lock_;	// one write() at a time
	std::uint32_t free_hint_ = FIRST_CLUSTER;	// where find_free_cluster starts (under write_lock_)
};

} // namespace fs::fat16
