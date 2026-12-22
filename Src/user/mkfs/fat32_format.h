#pragma once
// A new FAT32 volume (Microsoft's FAT specification, fatgen103): its layout
// for a number of sectors, and the sectors to write, in the order mkfs
// writes them. Plain C++ (standard headers only): sbin/mkfs uses it,
// tools/tests builds it for the host (fsck.fat checks what it makes).
//
// The choices: sectors per cluster by the volume's size as
// tools/make_data_disk.sh chooses (64 from 8GB, 8 from 512MB, else 1), 32
// reserved sectors or a few more so the data starts on a cluster boundary,
// two FATs, the root directory in cluster 2, the FSInfo sector at 1, the
// boot sector's backup at 6 (and the FSInfo's at 7).
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mkfs::fat32_format {

constexpr std::uint32_t SECTOR_SIZE = 512;
constexpr std::uint32_t FATS = 2;
constexpr std::uint32_t ROOT_CLUSTER = 2;
constexpr std::uint32_t FS_INFO_SECTOR = 1;
constexpr std::uint32_t BACKUP_BOOT_SECTOR = 6;
constexpr std::uint32_t MIN_CLUSTERS = 65525;	// fewer is FAT16 (the count decides)
constexpr std::uint32_t MAX_CLUSTERS = 0x0FFFFFF5;	// 28-bit entries, the top values reserved
constexpr std::uint32_t LABEL_LENGTH = 11;

enum class Refusal : std::uint8_t {
	NONE,
	TOO_SMALL,	// fewer than MIN_CLUSTERS clusters even of one sector
	TOO_BIG,	// more than 2^32 - 1 sectors, or more than MAX_CLUSTERS clusters
};

struct Layout {
	std::uint32_t sectors;		// of the volume
	std::uint32_t hidden_sectors;	// before it on the disk (the partition's first sector)
	std::uint32_t sectors_per_cluster;
	std::uint32_t reserved_sectors;
	std::uint32_t fat_sectors;	// of each FAT
	std::uint32_t clusters;

	std::uint32_t first_data_sector() const { return reserved_sectors + FATS * fat_sectors; }
};

// The layout of a volume of sectors from first_sector on its disk
std::optional<Layout> plan(std::uint64_t sectors, std::uint64_t first_sector, Refusal &refusal);

// A volume label: at most 11 characters of letters, digits, space and
// ! # $ % & ' ( ) - @ ^ _ ` { } ~, upper case (lower case made upper);
// nullopt if it can't be one
std::optional<std::string> label_of(std::string_view text);

// Sectors to write, from first_sector of the volume: bytes, or zeros if empty
struct Write {
	std::uint64_t first_sector;
	std::uint64_t sectors;
	std::vector<std::uint8_t> bytes;
};

// Everything the new volume needs written, in order: the FATs (zeros, then
// their first sectors), the root directory's cluster (with the label), the
// reserved sectors, the boot sector last (until it is there, nothing takes
// the partition for a volume). label: from label_of, "" for none.
std::vector<Write> writes(const Layout &layout, std::string_view label, std::uint32_t volume_id);

} // namespace mkfs::fat32_format
