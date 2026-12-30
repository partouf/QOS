#pragma once
// What goes where on the disk (Docs/Installer.md). Pure (host-tested,
// tools/tests/installer_test.cpp).
#include "mbr_sector.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace installer::layout {

constexpr std::uint64_t SECTORS_PER_MB = 2048;
// The first partition after QOS's starts here: QOS's volume, 32MB now, can
// grow up to it (the user's choice, 2026-12-30)
constexpr std::uint64_t FIRST_FREE = 128 * SECTORS_PER_MB;
constexpr std::uint64_t LEAST_SECTORS = 64 * SECTORS_PER_MB;	// of a partition: FAT32 can't do with much less
constexpr std::uint32_t MOST_VOLUMES = mbr_sector::MOST_ENTRIES - 1;
constexpr std::string_view DATA = "data";	// where packages and homes are

enum class FileSystem : std::uint8_t {
	EXT4,
	FAT32,
};
std::string_view name_of(FileSystem file_system);
std::optional<FileSystem> file_system_in(std::string_view text);

// One of the partitions after QOS's
struct Volume {
	std::uint64_t sectors;	// 0: the rest of the disk
	FileSystem file_system;
	std::string name;	// mounted at /name; empty: not mounted
};

// "200G", "500M", "1T" in sectors; "rest": 0
std::optional<std::uint64_t> sectors_in(std::string_view text);
std::string size_text(std::uint64_t sectors);	// the same, "rest" for 0

// QOS's own partition, as much of 32MB as the disk has
mbr_sector::Entry qos_partition(std::uint64_t disk_sectors);

// The table's entries, QOS's first; nothing if they don't fit. The last may
// be the rest of the disk
std::optional<std::vector<mbr_sector::Entry>> entries_of(std::span<const Volume> volumes, std::uint64_t disk_sectors);

bool is_mount_name(std::string_view name);
// A name useradd takes that has room for its keys (/users/NAME.key)
bool is_user_name(std::string_view name);

} // namespace installer::layout
