#pragma once

// The QOS file system on an Image: reading and writing its tables, which
// sectors are taken, allocating runs of sectors and a file's contents.

#include "format.h"
#include "image.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace qosfs {

// A file entry's place: which table (by sector) and which record in it.
struct Slot {
	std::uint16_t table_sector = 0;
	std::size_t index = 0;
};

struct FreeSpace {
	std::uint32_t sectors = 0;
	std::uint32_t largest_run = 0;
};

class FileSystem {
public:
	explicit FileSystem(Image &image) : image_(image) {}

	Image &image() { return image_; }
	const Image &image() const { return image_; }

	Vdir read_vdir() const;
	void write_vdir(const Vdir &vdir);
	FileTable read_table(std::uint16_t sector) const;
	void write_table(const FileTable &table);

	// The first file table's sector of a directory ("" = the root); throws Error if there is none.
	std::uint16_t table_sector(std::string_view directory) const;

	// A directory's file tables, from the one in sector on; throws Error if
	// the list of them is broken.
	std::vector<FileTable> read_tables(std::uint16_t sector) const;

	// The root's tables first, then every directory's, in VDIR order, with the directory's name.
	std::vector<std::pair<std::string, FileTable>> all_tables() const;

	// Which sectors (index 0..MAX_SECTOR) are taken, leaving out one file entry if given.
	std::vector<bool> used_sectors(std::optional<Slot> except = std::nullopt) const;

	FreeSpace free_space() const;

	// The first run of `count` sectors free in `used`: within the image, or
	// with `grow` also past its end (the image is made longer). Throws Error if none.
	std::uint16_t allocate(std::uint32_t count, const std::vector<bool> &used, bool grow);

	// A file's contents (its size in bytes); throws Error for a broken entry.
	std::vector<unsigned char> read_data(const FileEntry &file) const;

	// Write data into the file's sectors and zero the rest of them.
	void write_data(const FileEntry &file, std::span<const unsigned char> data);

private:
	Image &image_;
};

} // namespace qosfs
