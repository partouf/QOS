#pragma once

// FAT16 in the module fs (Docs/Fat16.md): its boot sector and layout, and
// a Volume that checks one and works on it. What FAT16 shares with FAT32
// (directory entries, long and 8.3 names) is in fat_entries.h; the
// interface fs uses is fat::Volume (fat_volume.h). Only in the module:
// stage 2 never reads FAT.
//
// FAT16's own: 16-bit FAT entries, and a root directory of a fixed size in
// its own area between the FATs and the clusters.
//
// All sector numbers in a Volume are the device's (the volume's first
// sector already added), all cluster numbers the FAT's (data from 2).

#include "fat/fat_caches.h"
#include "fat/fat_volume.h"
#include "qos/spinlock.h"
#include "qos/storage/block_device.h"

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace fs::fat16 {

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

// FAT16 entries
constexpr std::uint16_t CLUSTER_FREE = 0x0000;
constexpr std::uint16_t CLUSTER_BAD = 0xFFF7;
constexpr std::uint16_t CLUSTER_END_MIN = 0xFFF8;	// FFF8-FFFF end a chain
constexpr std::uint16_t CLUSTER_END = 0xFFFF;		// what is written

// The cluster counts that make a volume FAT16 (the count decides, nothing else)
constexpr std::uint32_t FAT16_MIN_CLUSTERS = 4085;
constexpr std::uint32_t FAT16_MAX_CLUSTERS = 65524;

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

	std::uint32_t cluster_bytes() const { return sectors_per_cluster * fat::SECTOR_SIZE; }
	std::uint32_t last_cluster() const { return cluster_count + 1; }
	bool is_data_cluster(const std::uint32_t cluster) const
	{
		return cluster >= fat::FIRST_CLUSTER && cluster <= last_cluster();
	}
	std::uint32_t first_sector_of(const std::uint32_t cluster) const
	{
		return first_data_sector + (cluster - fat::FIRST_CLUSTER) * sectors_per_cluster;
	}
};

// Check sector as the boot sector of a volume at first_sector with at
// most available sectors; fills layout. Refusal::NONE if it is FAT16.
fat::Refusal check_boot_sector(const std::uint8_t (&sector)[fat::SECTOR_SIZE], std::uint32_t first_sector,
	std::uint32_t available, Layout &layout);

namespace detail {
class DirectoryCursor;	// fat16.cpp: walks a directory's slots
} // namespace detail

// A FAT16 volume. A write puts the data first, then the FAT entries
// (every copy), the directory entry's size last, so a reader sees the old
// size or the new one, and a write cut short leaves at most clusters taken
// beyond the file's size (a chain longer than the size, which fsck.fat
// trims) or owned by no file (lost clusters), never a size beyond the data.
class Volume final : public fat::Volume {
public:
	// The volume at first_sector of device, at most sectors long (a
	// partition's, or the whole disk's); NONE if it is FAT16, and from then
	// on this volume
	fat::Refusal open(qos::storage::BlockDevice &device, std::uint32_t first_sector, std::uint32_t sectors);
	const Layout &layout() const { return layout_; }

	std::string_view kind() const override { return "FAT16"; }
	std::uint32_t first_sector() const override { return layout_.first_sector; }
	std::uint32_t cluster_count() const override { return layout_.cluster_count; }
	std::uint32_t cluster_bytes() const override { return layout_.cluster_bytes(); }

	bool entry(std::uint32_t directory, std::uint32_t index, fat::Found &found) override;
	bool lookup(std::string_view path, fat::Found &found, bool &is_root) override;
	bool read(const fat::DirEntry &file, std::uint32_t offset, void *buffer, std::uint32_t count,
		std::uint32_t &done) override;
	bool write(std::string_view path, std::uint32_t offset, const void *data, std::uint32_t count,
		std::uint32_t &done) override;
	// The root directory has a fixed size: create fails when it is full (a
	// subdirectory grows by a cluster)
	bool create(std::string_view path) override;
	bool make_directory(std::string_view path) override;
	bool remove(std::string_view path) override;
	// The new entry is written before the old one (and its long name) is
	// marked deleted: cut short, both name the clusters. A file at to is
	// replaced: the new entry is written over its entry, then its clusters
	// are freed.
	bool rename(std::string_view from, std::string_view to) override;
	bool free_clusters(std::uint32_t &count) override;
	// The file at path executable or not, a module or not (fs::set_flags):
	// its attribute SYSTEM in place, its alias rewritten with a long name
	// keeping the name it shows (EXECUTABLE_EXTENSION, fat_entries.h)
	bool set_flags(std::string_view path, bool executable, bool module) override;
	bool truncate(std::string_view path, std::uint32_t size) override;

	// The FAT's entry for cluster (first copy); false if the device fails
	bool next_cluster(std::uint32_t cluster, std::uint16_t &next);

private:
	// Where a directory entry is
	struct Slot {
		std::uint32_t sector;
		std::uint32_t offset;
	};
	static constexpr std::uint32_t MAX_SLOTS = fat::LONG_NAME_PARTS + 1;	// a long name's parts and its entry
	static constexpr std::uint32_t MAX_ALIAS_NUMBER = 9999;	// "~1" to "~9999"
	// The entry called name in directory (its long or 8.3 name, any case),
	// looked for from where the latest lookup there found its name, then
	// from the start up to there
	bool find_in(std::uint32_t directory, std::string_view name, fat::Found &found);
	// What place() needs to know of a directory, from one pass over it
	struct Survey {
		bool is_name_taken = false;	// an entry is called the name asked about (long or 8.3, any case)
		std::vector<fat::ShortName> short_names;	// its 8.3 names, sorted, if asked for
		Slot slots[MAX_SLOTS];	// the first free slots in a row (deleted ones, or from the end mark on)
		std::uint32_t run = 0;	// how many of them (fewer than asked: the directory must grow)
		std::uint32_t last_cluster = 0;	// the directory's last (with a run too short)
	};
	// One pass over directory into survey: up to count free slots in a
	// row, whether an entry is called name (empty: not asked; it stops
	// there), its 8.3 names if with_short_names. False if the device failed.
	bool survey_directory(std::uint32_t directory, std::uint32_t count, std::string_view name, bool with_short_names,
		Survey &survey);
	// survey's run of free slots made count long by clusters of zeros at
	// the end of directory (not the root: its size is fixed)
	bool grow(std::uint32_t directory, std::uint32_t count, Survey &survey);
	// entry (all but its name and case flags) into directory as name: an
	// 8.3 entry where name fits and isn't to be executable, else a long
	// name before an alias of it that no entry there has
	// (EXECUTABLE_EXTENSION if executable); must_be_new: refused if an
	// entry there is called name already; made (if not nullptr): the new
	// entry as a lookup would find it. Under write_lock_.
	bool place(std::uint32_t directory, std::string_view name, bool executable, fat::DirEntry entry, bool must_be_new,
		fat::Found *made = nullptr);
	// The cluster of the directory at parent ("": the root); false if it isn't one
	bool directory_at(std::string_view parent, std::uint32_t &directory);
	// 32 bytes (a DirEntry or a LongNameEntry) into a slot
	bool write_slot(std::uint32_t sector, std::uint32_t offset, const void *slot);
	bool mark_deleted(std::uint32_t sector, std::uint32_t offset);
	// Its entry (unless keep_entry: it was written over) and long name
	// marked deleted. Under write_lock_.
	bool delete_entry(const fat::Found &file, bool keep_entry = false);
	// Free the chain from cluster on. Under write_lock_.
	bool free_chain(std::uint32_t cluster);
	// Whether the directory that starts at that cluster holds nothing but
	// . and .. (false too if it can't be read)
	bool is_empty(std::uint32_t directory);
	// The directory a directory (its first cluster) is in, from its ".."
	// entry (fat::ROOT: the root); false if it can't be read or has none
	bool parent_of(std::uint32_t directory, std::uint32_t &parent);
	// Its ".." entry made to name parent (a directory moved to another)
	bool set_parent(std::uint32_t directory, std::uint32_t parent);
	// Whether directory is inside (or is) the one that starts at cluster
	// moved: walked up through the ".." entries. Refused (true) if a step
	// can't be read.
	bool is_within(std::uint32_t directory, std::uint32_t moved);
	// Set cluster's entry in every copy of the FAT
	bool set_cluster(std::uint32_t cluster, std::uint16_t value);
	// A free cluster, searched from free_hint_ on (and around); 0 if the
	// volume is full. Under write_lock_; it stays free until set_cluster.
	bool find_free_cluster(std::uint32_t &cluster);
	// A run of free clusters one after another, first and length (1 to
	// wanted), as find_free_cluster finds its first; false if the volume
	// is full. Under write_lock_; they stay free until link_run.
	bool find_free_run(std::uint32_t wanted, std::uint32_t &first, std::uint32_t &length);
	// The run's entries made a chain that ends at its last cluster, a FAT
	// sector read and written once for all of its entries in it (in every
	// copy). Under write_lock_.
	bool link_run(std::uint32_t first, std::uint32_t length);
	// Write count bytes from data into the clusters from cluster on (one
	// after another on the disk: one cluster, or a run) from in_cluster:
	// whole sectors straight from data in one write, partial ones read,
	// changed and written
	bool write_in_clusters(std::uint32_t cluster, std::uint32_t in_cluster, const std::uint8_t *data,
		std::uint32_t count);
	// The directory entry's size and first cluster, in place
	bool update_entry(const fat::Found &file, std::uint32_t size, std::uint16_t first_cluster);

	friend class detail::DirectoryCursor;

	qos::storage::BlockDevice *device_ = nullptr;
	Layout layout_{};
	qos::SpinLock write_lock_;	// one write() at a time
	std::uint32_t free_hint_ = fat::FIRST_CLUSTER;	// where find_free_cluster starts (under write_lock_)
	fat::ChainPositions positions_;	// where read() and write() got to in files' chains
	fat::Lookups lookups_;	// lookup()'s latest paths
	fat::ListPositions listings_;	// where entry()'s listings got to
	fat::LookupPlaces lookup_places_;	// where lookup() found names
};

} // namespace fs::fat16
