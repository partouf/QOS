// FAT volumes as the module fs serves them (fat_files.h)
#include "fat/fat_files.h"

#include "layers/layer.h"

#include "qos/text_line.h"
#include "qos/modules/ata.h"
#include "qos/modules/debug.h"

#include <algorithm>
#include <cstdint>
#include <span>
#include <string_view>

namespace fs::fat_files::detail {

constexpr std::uint32_t MOST_FILE_SIZE = 0xFFFFFFFF;	// FAT keeps it in 32 bits

// A FAT entry as an fs::Entry. FAT has no "executable": QOS marks it in
// the short name's extension (fat::EXECUTABLE_EXTENSION, Docs/Fat32.md).
Listed entry_of(const fat::Found &found)
{
	if (found.is_directory()) {
		auto directory = layers::entry_named(found.name_view(), Type::DIRECTORY, NO_SIZE);
		directory.clearance = fat::CLEARANCE_DEFAULT;
		directory.modified = fat::seconds_of(found.entry.written_date, found.entry.written_time);
		return directory;
	}
	auto result = layers::entry_named(found.name_view(), Type::REGULAR, found.entry.size);
	result.modified = fat::seconds_of(found.entry.written_date, found.entry.written_time);
	result.flags = (fat::is_executable(found.entry) ? EXECUTABLE : 0) | (fat::is_module(found.entry) ? MODULE : 0);
	result.clearance = fat::clearance_of(found.entry);	// FAT keeps none: the default, or an executable's (fat_entries.h)
	return result;
}

// The first cluster of the directory at path (fat::ROOT for ""); false
// if it isn't one
bool directory_of(fat::Volume &volume, const std::string_view path, std::uint32_t &directory)
{
	fat::Found found;
	bool is_root = false;
	if (!volume.lookup(path, found, is_root) || (!is_root && !found.is_directory())) {
		return false;
	}
	directory = is_root ? fat::ROOT : found.first_cluster();
	return true;
}

} // namespace fs::fat_files::detail

namespace fs::fat_files {

bool OpenedVolume::open(const ata::Disk disk, const std::uint32_t first_sector, const std::uint32_t sectors)
{
	blocks_.attach(disk, ata::sectors(disk));
	if (fat16_.open(blocks_, first_sector, sectors) == fat::Refusal::NONE) {
		opened_ = &fat16_;
	} else if (fat32_.open(blocks_, first_sector, sectors) == fat::Refusal::NONE) {
		opened_ = &fat32_;
	} else {
		return false;
	}
	disk_ = disk;
	sectors_ = sectors;
	return true;
}

void print_opened(const std::string_view purpose, const ata::Disk disk, const fat::Volume &volume)
{
	qos::TextLine line;
	line.add("fs: ").add(purpose).add(volume.kind()).add(" on disk ").add_number(static_cast<std::uint32_t>(disk));
	if (volume.first_sector() != 0) {
		line.add(", partition at sector ").add_number(volume.first_sector());
	}
	line.add(", label ").add(volume.label()).add(", ").add_number(volume.cluster_count()).add(" clusters of ");
	line.add_number(volume.cluster_bytes()).add(" bytes\n");
	debug::print(line.view());
}

bool status(fat::Volume &volume, const std::string_view path, Listed &result)
{
	fat::Found found;
	bool is_root = false;
	if (!volume.lookup(path, found, is_root)) {
		return false;
	}
	result = is_root ? layers::entry_named(layers::name_of(path), Type::DIRECTORY, NO_SIZE) : detail::entry_of(found);
	return true;
}

std::uint32_t read(fat::Volume &volume, const std::string_view path, const std::uint64_t offset, const std::span<char> buffer)
{
	fat::Found found;
	bool is_root = false;
	std::uint32_t done = 0;
	if (!volume.lookup(path, found, is_root) || is_root || found.is_directory()
		|| !volume.read(found.entry, static_cast<std::uint32_t>(std::min<std::uint64_t>(offset, detail::MOST_FILE_SIZE)), buffer.data(), buffer.size(), done)) {
		return FAILED;
	}
	return done;
}

std::uint32_t write(fat::Volume &volume, const std::string_view path, const std::uint64_t offset,
	const std::span<const char> data)
{
	if (offset > detail::MOST_FILE_SIZE) {
		return FAILED;
	}
	const auto from = static_cast<std::uint32_t>(offset);
	const auto count = static_cast<std::uint32_t>(std::min<std::size_t>(data.size(), detail::MOST_FILE_SIZE - from));
	std::uint32_t done = 0;
	return volume.write(path, from, data.data(), count, done) ? done : FAILED;
}

bool set_flags(fat::Volume &volume, const std::string_view path, const std::uint32_t flags)
{
	return volume.set_flags(path, (flags & EXECUTABLE) != 0, (flags & MODULE) != 0);
}

bool truncate(fat::Volume &volume, const std::string_view path, const std::uint64_t size)
{
	return size <= detail::MOST_FILE_SIZE && volume.truncate(path, static_cast<std::uint32_t>(size));
}

bool entry(fat::Volume &volume, const std::string_view directory, const std::uint32_t index, Listed &result)
{
	std::uint32_t cluster;
	fat::Found found;
	if (!detail::directory_of(volume, directory, cluster) || !volume.entry(cluster, index, found)) {
		return false;
	}
	result = detail::entry_of(found);
	return true;
}

bool space(fat::Volume &volume, Space &space)
{
	std::uint32_t free = 0;
	if (!volume.free_clusters(free)) {
		return false;
	}
	space = Space{volume.kind() == "FAT16" ? VolumeKind::FAT16 : VolumeKind::FAT32, volume.cluster_bytes(),
		volume.cluster_count(), free};
	return true;
}

} // namespace fs::fat_files
