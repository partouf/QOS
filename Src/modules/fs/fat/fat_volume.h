#pragma once

// A FAT volume as the module fs uses it, whichever kind: fat16::Volume
// (fat16.h) and fat32::Volume (fat32.h) both are one. A volume is opened on
// a BlockDevice at a given first sector (the whole disk: 0, or a
// partition's), and from then on works in buffers of its own on the stack,
// so several processors may read at once; writes go one at a time. Paths
// are "a/b/c" from the volume's root, compared without regard to case,
// with the long or the 8.3 name of each part.

#include "fat/fat_entries.h"

#include <cstdint>
#include <string_view>

namespace fs::fat {

// Why a volume isn't of the kind asked for (for the line fs prints)
enum class Refusal : std::uint8_t {
	NONE,
	NO_SIGNATURE,		// no 0x55 0xAA, or no jump: not a boot sector
	NOT_512_BYTES,
	BAD_FIELD,		// a field of the boot sector that can't be right
	OTHER_KIND,		// FAT, but another kind by its cluster count (FAT12, FAT16, FAT32)
	PAST_THE_END,		// bigger than the disk or the partition
};

class Volume {
public:
	std::string_view label() const;	// without the padding
	virtual std::string_view kind() const = 0;	// "FAT16", "FAT32"
	virtual std::uint32_t first_sector() const = 0;	// on the device
	virtual std::uint32_t cluster_count() const = 0;
	virtual std::uint32_t cluster_bytes() const = 0;

	// The entry index of directory (ROOT or a directory's first cluster),
	// counting only what fs shows (not deleted entries, long name parts,
	// the volume label, "." and ".."); false past the last one, or if the
	// device fails or the directory's chain is broken
	virtual bool entry(std::uint32_t directory, std::uint32_t index, Found &found) = 0;

	// What path names; "" is the root, which has no entry: then is_root is
	// set and found is left alone
	virtual bool lookup(std::string_view path, Found &found, bool &is_root) = 0;

	// Read up to count bytes of the file from offset into buffer; done says
	// how many (fewer at its end, 0 from there on). False if the device
	// fails or the chain is shorter than the size, broken or loops; nothing
	// outside [buffer, buffer + done) is written.
	virtual bool read(const DirEntry &file, std::uint32_t offset, void *buffer, std::uint32_t count,
		std::uint32_t &done) = 0;

	// Write count bytes from data into the file at path from offset; done
	// says how many. offset may be at most the file's size (no holes);
	// writing past the size makes it grow. Fewer bytes (true, done < count)
	// when the volume is full. False if there is no such file, it is a
	// directory, offset is past its size, or the device fails.
	virtual bool write(std::string_view path, std::uint32_t offset, const void *data, std::uint32_t count,
		std::uint32_t &done) = 0;

	// A new empty file at path (its directory must exist), 8.3 names only
	// (make_short_name); false if the name doesn't fit, something by that
	// name exists, the directory doesn't or can't take it, or the device fails
	virtual bool create(std::string_view path) = 0;

	// A new empty directory at path (its parent must exist; a long name
	// where it doesn't fit 8.3, as for a file): its first cluster ("." and
	// ".." in it, zeros after them) and the FAT first, then its entry;
	// false if something by that name exists, the parent doesn't or can't
	// take it, the volume is full, or the device fails
	virtual bool make_directory(std::string_view path) = 0;

	// Delete the file at path (not a directory): its entry and long name
	// marked deleted, then its clusters freed
	virtual bool remove(std::string_view path) = 0;

	// The file at from (not a directory) at to: a new 8.3 name, a new
	// directory or both; a file at to is replaced
	virtual bool rename(std::string_view from, std::string_view to) = 0;

	// How many clusters are free: counted in the FAT (the copy read), a
	// sector at a time; false if the device fails
	virtual bool free_clusters(std::uint32_t &count) = 0;

	// The file at path executable or not, a module or not: its alias's
	// extension is EXECUTABLE_EXTENSION or not (fat_entries.h, a long name
	// keeping the name it shows), its attribute SYSTEM set or not. False if
	// there is no such file or the device fails.
	virtual bool set_flags(std::string_view path, bool executable, bool module) = 0;

	// The file at path size bytes long, if it is that long or longer: its
	// size in its entry first, then the clusters past it freed (cut short:
	// at most clusters stay taken that no file owns). False if there is no
	// such file, it is shorter, or the device fails.
	virtual bool truncate(std::string_view path, std::uint32_t size) = 0;

protected:
	~Volume() = default;	// never deleted through this interface
	char label_[11] = {};	// padded with spaces; "NO NAME    " without one
};

} // namespace fs::fat
