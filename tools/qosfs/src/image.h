#pragma once

// A disk image file, held in memory as a whole. Changes are made there
// and written back by save(), only if anything changed; a command that
// fails before save() leaves the file as it was.

#include <cstdint>
#include <filesystem>
#include <span>
#include <vector>

namespace qosfs {

class Image {
public:
	// Throws Error if the file can't be read, isn't whole sectors or is too small.
	explicit Image(std::filesystem::path path);

	// A new file of zeros: an empty file system (both table counts 0), no boot sector.
	static void create(const std::filesystem::path &path, std::uint32_t sectors);

	const std::filesystem::path &path() const { return path_; }
	std::uint32_t sector_count() const;

	// Whether sectors first..first+count-1 all exist (sector 0 never does).
	bool contains(std::uint32_t first, std::uint32_t count) const;

	// Sector `number` (from 1); throws Error outside the image.
	std::span<const unsigned char> sector(std::uint32_t number) const;
	std::span<unsigned char> writable_sector(std::uint32_t number);

	// Make the image at least `sectors` long (zeros).
	void grow_to(std::uint32_t sectors);

	void save();

private:
	void check(std::uint32_t number) const;

	std::filesystem::path path_;
	std::vector<unsigned char> data_;
	bool modified_ = false;
};

} // namespace qosfs
