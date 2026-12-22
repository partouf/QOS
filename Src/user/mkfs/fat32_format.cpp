// A new FAT32 volume (fat32_format.h). Offsets of the boot sector's fields
// and the FSInfo sector's are fatgen103's.
#include "fat32_format.h"

#include <algorithm>
#include <cstring>

namespace mkfs::fat32_format::detail {

constexpr std::uint64_t SECTORS_8GB = std::uint64_t{8} << 30 >> 9;
constexpr std::uint64_t SECTORS_512MB = std::uint64_t{512} << 20 >> 9;
constexpr std::uint32_t FIRST_RESERVED = 32;
constexpr std::uint8_t MEDIA_FIXED = 0xF8;
constexpr std::uint32_t END_OF_CHAIN = 0x0FFFFFFF;
// FAT entry 1: end of chain with the "clean" and "no errors" bits set
constexpr std::uint32_t CLEAN_ENTRY = 0x0FFFFFFF;
constexpr std::uint8_t ATTRIBUTE_VOLUME_ID = 0x08;
constexpr std::uint16_t DATE_1980_01_01 = (0 << 9) | (1 << 5) | 1;

void put_16(std::uint8_t *at, const std::uint16_t value)
{
	at[0] = static_cast<std::uint8_t>(value);
	at[1] = static_cast<std::uint8_t>(value >> 8);
}

void put_32(std::uint8_t *at, const std::uint32_t value)
{
	put_16(at, static_cast<std::uint16_t>(value));
	put_16(at + 2, static_cast<std::uint16_t>(value >> 16));
}

std::uint32_t sectors_per_cluster_for(const std::uint64_t sectors)
{
	return sectors >= SECTORS_8GB ? 64 : sectors >= SECTORS_512MB ? 8 : 1;
}

bool is_label_character(const char c)
{
	constexpr std::string_view OTHERS = " !#$%&'()-@^_`{}~";
	return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || OTHERS.find(c) != std::string_view::npos;
}

// The label padded with spaces to 11, or "NO NAME"
void put_label(std::uint8_t *at, const std::string_view label)
{
	const std::string_view text = label.empty() ? "NO NAME" : label;
	std::memset(at, ' ', LABEL_LENGTH);
	std::memcpy(at, text.data(), std::min<std::size_t>(text.size(), LABEL_LENGTH));
}

std::vector<std::uint8_t> boot_sector(const Layout &layout, const std::string_view label, const std::uint32_t volume_id)
{
	std::vector<std::uint8_t> sector(SECTOR_SIZE, 0);
	auto *at = sector.data();
	at[0x00] = 0xEB;	// jmp 0x5A
	at[0x01] = 0x58;
	at[0x02] = 0x90;
	std::memcpy(at + 0x03, "QOS     ", 8);
	put_16(at + 0x0B, SECTOR_SIZE);
	at[0x0D] = static_cast<std::uint8_t>(layout.sectors_per_cluster);
	put_16(at + 0x0E, static_cast<std::uint16_t>(layout.reserved_sectors));
	at[0x10] = FATS;
	// 0x11 root entries, 0x13 sectors (16 bits), 0x16 FAT size (16 bits): 0 on FAT32
	at[0x15] = MEDIA_FIXED;
	put_16(at + 0x18, 63);	// sectors per track, heads: a usual geometry, only for the BIOS
	put_16(at + 0x1A, 255);
	put_32(at + 0x1C, layout.hidden_sectors);
	put_32(at + 0x20, layout.sectors);
	put_32(at + 0x24, layout.fat_sectors);
	// 0x28 flags 0: the FATs mirrored; 0x2A version 0.0
	put_32(at + 0x2C, ROOT_CLUSTER);
	put_16(at + 0x30, FS_INFO_SECTOR);
	put_16(at + 0x32, BACKUP_BOOT_SECTOR);
	at[0x40] = 0x80;	// drive number: a hard disk
	at[0x42] = 0x29;	// the next three fields are there
	put_32(at + 0x43, volume_id);
	put_label(at + 0x47, label);
	std::memcpy(at + 0x52, "FAT32   ", 8);
	at[0x5A] = 0xF4;	// boot code: hlt, then jump back to it (not bootable)
	at[0x5B] = 0xEB;
	at[0x5C] = 0xFD;
	at[510] = 0x55;
	at[511] = 0xAA;
	return sector;
}

std::vector<std::uint8_t> fs_info(const Layout &layout)
{
	std::vector<std::uint8_t> sector(SECTOR_SIZE, 0);
	auto *at = sector.data();
	put_32(at + 0, 0x41615252);
	put_32(at + 484, 0x61417272);
	put_32(at + 488, layout.clusters - 1);	// free: all but the root directory's
	put_32(at + 492, ROOT_CLUSTER + 1);	// where to look for a free one
	put_32(at + 508, 0xAA550000);
	return sector;
}

std::vector<std::uint8_t> first_fat_sector()
{
	std::vector<std::uint8_t> sector(SECTOR_SIZE, 0);
	put_32(sector.data() + 0, 0x0FFFFF00 | MEDIA_FIXED);
	put_32(sector.data() + 4, CLEAN_ENTRY);
	put_32(sector.data() + 4 * ROOT_CLUSTER, END_OF_CHAIN);	// the root directory: one cluster
	return sector;
}

// The root directory's first sector: the label's entry, if there is one
std::vector<std::uint8_t> root_sector(const std::string_view label)
{
	std::vector<std::uint8_t> sector(SECTOR_SIZE, 0);
	if (!label.empty()) {
		put_label(sector.data(), label);
		sector[11] = ATTRIBUTE_VOLUME_ID;
		put_16(sector.data() + 16, DATE_1980_01_01);	// created
		put_16(sector.data() + 18, DATE_1980_01_01);	// accessed
		put_16(sector.data() + 24, DATE_1980_01_01);	// written
	}
	return sector;
}

} // namespace mkfs::fat32_format::detail

namespace mkfs::fat32_format {

std::optional<Layout> plan(const std::uint64_t sectors, const std::uint64_t first_sector, Refusal &refusal)
{
	refusal = Refusal::NONE;
	if (sectors > 0xFFFFFFFFu) {
		refusal = Refusal::TOO_BIG;
		return std::nullopt;
	}
	Layout layout{};
	layout.sectors = static_cast<std::uint32_t>(sectors);
	layout.hidden_sectors = static_cast<std::uint32_t>(std::min<std::uint64_t>(first_sector, 0xFFFFFFFFu));
	layout.sectors_per_cluster = detail::sectors_per_cluster_for(sectors);
	if (sectors <= detail::FIRST_RESERVED) {
		refusal = Refusal::TOO_SMALL;
		return std::nullopt;
	}
	// A FAT for every cluster the volume could have without its FATs: a
	// few sectors more than needed, never fewer
	const std::uint64_t most_clusters = (sectors - detail::FIRST_RESERVED) / layout.sectors_per_cluster;
	layout.fat_sectors = static_cast<std::uint32_t>(((most_clusters + 2) * 4 + SECTOR_SIZE - 1) / SECTOR_SIZE);
	const auto misalignment = (detail::FIRST_RESERVED + FATS * layout.fat_sectors) % layout.sectors_per_cluster;
	layout.reserved_sectors = detail::FIRST_RESERVED + (layout.sectors_per_cluster - misalignment) % layout.sectors_per_cluster;
	if (layout.first_data_sector() >= sectors) {
		refusal = Refusal::TOO_SMALL;
		return std::nullopt;
	}
	const std::uint64_t clusters = (sectors - layout.first_data_sector()) / layout.sectors_per_cluster;
	if (clusters < MIN_CLUSTERS) {
		refusal = Refusal::TOO_SMALL;
		return std::nullopt;
	}
	if (clusters > MAX_CLUSTERS) {
		refusal = Refusal::TOO_BIG;
		return std::nullopt;
	}
	layout.clusters = static_cast<std::uint32_t>(clusters);
	return layout;
}

std::optional<std::string> label_of(const std::string_view text)
{
	std::string label;
	for (const char c : text) {
		const char upper = c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
		if (!detail::is_label_character(upper)) {
			return std::nullopt;
		}
		label += upper;
	}
	if (label.size() > LABEL_LENGTH) {
		return std::nullopt;
	}
	return label;
}

std::vector<Write> writes(const Layout &layout, const std::string_view label, const std::uint32_t volume_id)
{
	std::vector<Write> result;
	result.push_back(Write{layout.reserved_sectors, std::uint64_t{FATS} * layout.fat_sectors, {}});
	for (std::uint32_t fat = 0; fat < FATS; ++fat) {
		result.push_back(Write{layout.reserved_sectors + std::uint64_t{fat} * layout.fat_sectors, 1,
			detail::first_fat_sector()});
	}
	result.push_back(Write{layout.first_data_sector(), layout.sectors_per_cluster, {}});
	result.push_back(Write{layout.first_data_sector(), 1, detail::root_sector(label)});
	result.push_back(Write{1, layout.reserved_sectors - 1, {}});
	const auto info = detail::fs_info(layout);
	const auto boot = detail::boot_sector(layout, label, volume_id);
	result.push_back(Write{FS_INFO_SECTOR, 1, info});
	result.push_back(Write{BACKUP_BOOT_SECTOR, 1, boot});
	result.push_back(Write{BACKUP_BOOT_SECTOR + 1, 1, info});
	result.push_back(Write{0, 1, boot});
	return result;
}

} // namespace mkfs::fat32_format
