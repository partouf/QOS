#pragma once
// FAT volumes as the module fs serves them (fat_files.cpp): opening one on
// an ATA disk (FAT16 or FAT32, whichever it is), and the exports' work on
// one, path by path, with fs's Entry. Used for the volume mounted at data
// (fat_layer.h) and for the test mode, a FAT disk serving every path
// (disk.cpp).
#include "block_devices.h"
#include "fat/fat16.h"
#include "fat/fat32.h"
#include "fat/fat_volume.h"

#include "qos/modules/ata.h"
#include "listed.h"
#include "qos/modules/fs.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace fs::fat_files {

// A FAT volume on an ATA disk: what open() found, nothing before
class OpenedVolume {
public:
	constexpr OpenedVolume() = default;

	// A FAT16 or FAT32 volume at first_sector of disk, at most sectors
	// long; false if there is none (then it stays as it was)
	bool open(ata::Disk disk, std::uint32_t first_sector, std::uint32_t sectors);
	fat::Volume *volume() const { return opened_; }	// nullptr: none
	ata::Disk disk() const { return disk_; }
	std::uint32_t sectors() const { return sectors_; }	// as open() was told

private:
	ata::Disk disk_{};
	std::uint32_t sectors_ = 0;
	block_devices::AtaBlocks blocks_;
	fat16::Volume fat16_;
	fat32::Volume fat32_;
	fat::Volume *opened_ = nullptr;
};

// "FAT32 on disk 0, partition at sector 65536, label DATA, 8000 clusters
// of 4096 bytes": what fs prints about a volume it opened
void print_opened(std::string_view purpose, ata::Disk disk, const fat::Volume &volume);

// The exports' work on volume, paths from its root ("" the root)
bool status(fat::Volume &volume, std::string_view path, Listed &result);
std::uint32_t read(fat::Volume &volume, std::string_view path, std::uint32_t offset, std::span<char> buffer);
std::uint32_t write(fat::Volume &volume, std::string_view path, std::uint32_t offset, std::span<const char> data);
bool entry(fat::Volume &volume, std::string_view directory, std::uint32_t index, Listed &result);
// A file's Entry::flags (EXECUTABLE, MODULE: fat::Volume::set_flags)
bool set_flags(fat::Volume &volume, std::string_view path, std::uint32_t flags);
bool truncate(fat::Volume &volume, std::string_view path, std::uint32_t size);
// Its kind, size and free clusters (counted in its FAT)
bool space(fat::Volume &volume, Space &space);

} // namespace fs::fat_files
