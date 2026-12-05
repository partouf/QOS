#pragma once

// FileSystem for the QOS format (Docs/FileSys.txt, structures in qos/storage/fs.h).
//
// Paths: "name" is looked up in the root directory's file table (sector 3),
// "directory/name" through the VDIR table (sector 2). Names are compared
// with the zero-padded name fields; attributes are ignored. Files are
// contiguous: File::first_block is the file's first block (sector - 1).
//
// Several processors may use one QosFs at once (the module fs serves
// programs on several APs). Every operation works in a sector buffer of its
// own on the stack, so reads need no lock (the device delivers each sector
// whole: old or new). Writes change sectors by reading, changing and
// writing them back (a partial data sector, the table sector with the new
// size): one write at a time, under write_lock_, held while the device
// writes (interrupts stay on). A read during a write sees the old size or
// the new one, and the data is written before the size.

#include "qos/spinlock.h"
#include "qos/storage/block_device.h"
#include "qos/storage/file_system.h"
#include "qos/storage/fs.h"

#include <cstdint>
#include <string_view>

namespace qos::storage {

class QosFs final : public FileSystem {
public:
	explicit QosFs(BlockDevice &device) : device_{device} {}

	bool open(std::string_view path, File &file) override;
	bool read(const File &file, void *buffer) override;

	// Read up to count bytes from offset into buffer; done says how many
	// (fewer at the end of the file, 0 from its end on). False if the
	// device fails. Whole sectors go straight into buffer, partial ones
	// through a sector of its own, so nothing outside [buffer, buffer +
	// done) is written.
	bool read(const File &file, std::uint32_t offset, void *buffer, std::uint32_t count, std::uint32_t &done);

	// Write count bytes from buffer into the file at path from offset;
	// done says how many. Within the sectors the file has (files are
	// contiguous; and at most 65535 bytes, the size field): fewer at the
	// end of its last sector. offset may be at most the file's size (no
	// holes); writing past the size makes it grow, the table entry being
	// written after the data. False if there is no such file, offset is
	// past its size, it is a core file (ATTR_CORE: the boot code finds
	// those by their sectors) or the device fails (then done says how many
	// bytes were written before that).
	bool write(std::string_view path, std::uint32_t offset, const void *buffer, std::uint32_t count, std::uint32_t &done);

	// Entry index of directory's file table ("" is the root); false past
	// the last one or if there is no such directory
	bool file_entry(std::string_view directory, std::uint32_t index, fs::FileEntry &entry);

	// Whether name is a directory of the VDIR table
	bool is_directory(std::string_view name);

	// Number of entries in directory's file table ("" is the root)
	std::uint32_t file_count(std::string_view directory);

	// Directory index of the VDIR table; false past the last one
	bool vdir_entry(std::uint32_t index, fs::DirEntry &entry);

private:
	// One sector, the working buffer of one operation (on its stack)
	struct Sector {
		alignas(4) std::uint8_t bytes[fs::SECTOR_SIZE];
	};

	// QOS sector numbers start at 1 (block = sector - 1); read into into
	bool read_table_sector(std::uint16_t sector, Sector &into);
	bool find_directory(std::string_view name, std::uint16_t &table_sector, Sector &work);
	// The file table sector and index of path's entry; the table is left
	// in table
	bool locate(std::string_view path, std::uint16_t &table_sector, std::uint32_t &index, Sector &table);

	BlockDevice &device_;
	SpinLock write_lock_;	// one write() at a time
};

} // namespace qos::storage
