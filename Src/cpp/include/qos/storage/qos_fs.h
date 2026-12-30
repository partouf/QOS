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
//
// A directory's files are in one file table or several, linked (TableWalk).
// A file gets the first free place in them; when there is none, a free
// sector becomes a table with the new entry, written before the last table
// is switched to point to it. A table that becomes empty stays the
// directory's, for its next files, until the directory is removed.
//
// Free space: the format has no map of it; a sector is free when no table
// points to it (sectors 1-3, the directories' file tables, every file's
// run: as many sectors as its size needs, fs::FileEntry::span()), as
// tools/qosfs sees it too. A file that grows past its run takes the
// sectors after it if they are free; otherwise it moves to a free run
// (preferably one with as much again free after it, so the next growth
// stays in place): the data is copied there and written first, then the
// entry is switched to it in one sector write; until then the new run is
// free for everyone and the old entry holds, so a cut-off move loses
// nothing.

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

	// Write count bytes from buffer into the file at path from offset; done
	// says how many. offset may be at most the file's size (no holes);
	// writing past the size makes it grow, the table entry being written
	// after the data; past its run it grows in place or moves (see above).
	// Fewer bytes when there is no room for it (then up to the end of its
	// last sector) or past 4GB - 1 (the size field). False if there is no such file, offset is
	// past its size, it is a core file (ATTR_CORE: the boot code finds
	// those by their sectors) or the device fails (then done says how many
	// bytes were written before that).
	bool write(std::string_view path, std::uint32_t offset, const void *buffer, std::uint32_t count, std::uint32_t &done);

	// File index of directory ("" is the root), through its tables; false past
	// the last one or if there is no such directory
	bool file_entry(std::string_view directory, std::uint32_t index, fs::FileEntry &entry);

	// Whether name is a directory of the VDIR table
	bool is_directory(std::string_view name);

	// Number of files in directory ("" is the root)
	std::uint32_t file_count(std::string_view directory);

	// Directory index of the VDIR table; false past the last one
	bool vdir_entry(std::uint32_t index, fs::DirEntry &entry);

	// A new empty file at path ("name" or "directory/name"), not
	// executable, without sectors (its sector is where it starts growing:
	// one that is free now). False if the name is empty
	// or longer than 12 characters, something by that name exists (in the
	// root also a directory), the directory doesn't exist, there is no free
	// sector, or the device fails.
	bool create(std::string_view path, std::uint8_t clearance);

	// A new empty directory name in the root (the format has no deeper
	// ones): a free sector becomes its file table (zeros, written first),
	// then its entry goes into the VDIR table (one sector written). False if
	// name is empty, longer than 14 characters or has a '/', something by
	// that name exists (a file in the root or a directory), the VDIR table
	// is full (25 directories), there is no free sector, or the device fails.
	bool make_directory(std::string_view name);

	// The empty directory name out of the VDIR table (one sector written);
	// its file tables are free from then on. False if there is no such
	// directory, it has files, or the device fails. A reader without the
	// lock that found the directory just before may take what is written
	// there next for a file table: a wrong answer for that one call.
	bool remove_directory(std::string_view name);

	// Remove the file at path from its table (its sectors are free from
	// then on). False if there is no such file, it is a core file, or the
	// device fails.
	bool remove(std::string_view path);

	// The file at from (its entry: sectors, size, attributes) at to: a new
	// name, a new directory or both. A file at to is replaced. Within one
	// table that is one sector written; otherwise the entry is written in
	// its new place first, then taken out of from's table (cut short, the
	// file is listed twice). False if there is no file at from, either is a
	// core file, to's name isn't valid (as for create) or is a directory,
	// to's directory doesn't exist or needs another table and there is no
	// free sector, or the device fails.
	bool rename(std::string_view from, std::string_view to);

	// The file at path's ATTR_EXECUTABLE and ATTR_MODULE as in flags (other
	// bits ignored): its entry's attributes, one table sector written. False
	// if there is no such file, it is a core file (its attributes are
	// ATTR_CORE), or the device fails.
	bool set_flags(std::string_view path, std::uint8_t flags);

	// The file at path size bytes long, if it is that long or longer: its
	// entry's size, one table sector written (the sectors past it are free
	// from then on: free space is counted from the sizes). False if there is
	// no such file, it is shorter, a core file, or the device fails.
	bool truncate(std::string_view path, std::uint32_t size);

	// What replace_core did
	enum class CoreReplacement : std::uint8_t {
		REPLACED,		// the entry is switched to the new run
		NOT_A_CORE_FILE,	// no core file by that name in the root
		NO_ROOM,		// no free run of the sectors it needs
		NOT_WRITTEN,		// writing or putting on the medium failed: the old file holds
		READS_BACK_DIFFERENTLY,	// the new run isn't what was written: the old file holds
		SWITCH_FAILED,		// the table sector write or its flush failed: the entry holds the
					// old file or the new one, each whole
	};
	// Puts everything written so far on the medium: true once it is there
	using Flush = bool (*)();

	// The core file name of the root (ATTR_CORE) replaced by the count
	// bytes of buffer (count > 0), so that a cut at any moment leaves the
	// old file or the new one whole: the bytes go into a free run (the
	// last sector padded with zeros), flush, the run read back and
	// compared, then the entry's sector and size switched to it in one
	// table sector write, flush. The old run is free from then on. Only for
	// a core file found by name (QKernel): the boot code finds QCore and
	// QCore2 by their sectors. Holds write_lock_ throughout.
	CoreReplacement replace_core(std::string_view name, const void *buffer, std::uint32_t count, Flush flush);

	// The sectors it can use: the device's, at most MAX_SECTOR (sector
	// numbers are 16 bits)
	std::uint32_t sector_count() const { return last_sector(); }
	// How many of them no file, table or core sector takes; false if the
	// device fails
	bool free_sectors(std::uint32_t &free);

private:
	// One sector, the working buffer of one operation (on its stack)
	struct Sector {
		alignas(4) std::uint8_t bytes[fs::SECTOR_SIZE];
	};

	// QOS sector numbers start at 1 (block = sector - 1); read into into
	bool read_table_sector(std::uint16_t sector, Sector &into);
	bool find_directory(std::string_view name, std::uint16_t &table_sector, Sector &work);

	// The file tables of a directory one after another, each read into the
	// sector given: while (walk.next()) { ... walk.table() ... }
	class TableWalk {
	public:
		TableWalk(QosFs &fs, const std::uint16_t first_table, Sector &into) : fs_{fs}, into_{into}, sector_{first_table} {}

		// False after the last one, or if the list is broken (failed())
		bool next();
		fs::FileTable &table() const { return *reinterpret_cast<fs::FileTable *>(into_.bytes); }
		std::uint16_t sector() const { return sector_; }
		// The device failed, or the list points outside itself or in a circle
		bool failed() const { return failed_; }

	private:
		QosFs &fs_;
		Sector &into_;
		std::uint16_t sector_;
		// A list that goes in a circle comes past mark_ again, which moves up
		// each time as many tables were read as before it, twice over
		std::uint16_t mark_ = 0;
		std::uint32_t read_ = 0;
		std::uint32_t next_mark_ = 1;
		bool failed_ = false;
	};

	// The sector of the file table path's entry is in, and its index there;
	// the table is left in table
	bool locate(std::string_view path, std::uint16_t &table_sector, std::uint32_t &index, Sector &table);
	// entry added to the directory whose first table is first_table: in the
	// first of its tables with room, else in a new one. Under write_lock_.
	bool add_entry(std::uint16_t first_table, const fs::FileEntry &entry, Sector &work);
	// The directory part of path: its first table's sector and the name after it
	bool split(std::string_view path, std::uint16_t &table_sector, std::string_view &name, Sector &work);

	// Take entry index out of table (the ones after it move up)
	static void take_out(fs::FileTable &table, std::uint32_t index);

	// The first run of count free sectors (QOS numbers, from 1); false if
	// there is none or the device fails. Under write_lock_.
	bool find_free_run(std::uint32_t count, std::uint32_t &first);
	// The last sector of the device a file may use (sector numbers are 16 bits)
	std::uint32_t last_sector() const;
	// The end (one past it) of a used run overlapping [first, first +
	// count) in overlap_end; false if none (failed: the device failed)
	bool find_overlap(std::uint32_t first, std::uint32_t count, std::uint32_t &overlap_end, bool &failed);
	// Copy the first size bytes of the run at from to the run at to
	bool copy_run(std::uint32_t from, std::uint32_t to, std::uint32_t size);
	// count bytes of buffer into the run at first, the last sector padded
	// with zeros
	bool write_run(std::uint32_t first, const std::uint8_t *buffer, std::uint32_t count);
	// Whether the run at first holds the count bytes of buffer, read from
	// the device two sectors at a time (a cache of single sectors, as the
	// module ata keeps, is passed by)
	bool run_holds(std::uint32_t first, const std::uint8_t *buffer, std::uint32_t count);

	static constexpr std::uint32_t MAX_SIZE = 0xFFFFFFFF;	// FileEntry::size is 32 bits

	BlockDevice &device_;
	SpinLock write_lock_;	// one change at a time
};

} // namespace qos::storage
