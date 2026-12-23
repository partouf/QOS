#pragma once

// The module ata's cache of disk sectors: blocks of SECTORS_PER_BLOCK
// sectors (a block starts at a multiple of it on the disk), on the kernel
// heap (init()), shared by all disks (Drive: IDE and AHCI alike). Every
// read and write of the module goes through it, so it always has the
// newest contents of a sector and nothing outside it can hold a stale one
// (other modules only ever get copies). Each sector of a block is valid
// (its contents are here) or not, and dirty (newer than the disk) or not.
//
//   - read of 1 sector: from the cache; a miss reads the whole block in
//     one disk command (the sectors after it are mostly read next: a
//     directory, a FAT), keeping the block's sectors that were already
//     valid. The table sectors of a file system are read this way, again
//     and again, so they stay in memory.
//   - read of more sectors (file data): straight from the disk into the
//     caller's buffer, then the cached ones copied over it (they may be
//     newer than the disk). Such reads don't fill the cache, so file data
//     doesn't push the tables out.
//   - write of 1 sector: into its block (not read first: the sector is all
//     new), marked dirty; the disk gets it on write_back()/flush() (the
//     module ata's background flush, a second after the first unflushed
//     write), or when the block is needed for another one. Once every
//     block holds a dirty sector, the writer's disk is written back and
//     flushed at once (so is a disk whose blocks must make room).
//   - write of more sectors: straight to the disk, and cached copies of
//     those sectors are updated (clean).
//
// Write order is kept per disk: a dirty sector reaches the disk after
// every sector that was written before it, and a direct write (more
// sectors) after every dirty sector written before it. So a file system
// that writes data first and the table entry afterwards never leaves an
// entry on the disk that points at data that isn't there yet. (So dirty
// sectors are written back one at a time, oldest first: a block may hold
// sectors written both before and after another block's.) The disk's own
// cache may still reorder, until flush().
//
// The least recently used block makes room for a new one: a free one
// first, then one without dirty sectors; if every block has dirty
// sectors, the victim's disk is written back and flushed first (only a
// disk under the same command lock: see below).
//
// Several processors may use it at once. Two locks:
//   - the cache lock, held briefly (interrupts off) for the block table and
//     copying a sector's data, never during a disk command. A read of 1
//     cached sector takes only this one, so it doesn't wait for the disk.
//   - the drive's command lock (Drive::command_lock: an IDE channel's, which
//     its two drives share, or an AHCI port's own), held for everything
//     that sends disk commands: a miss, a write, write_back, flush.
//     Interrupts stay on.
// The command lock is taken first. A miss marks its block loading while
// the disk reads into it, without the cache lock; a hit on a sector that
// isn't valid, or in a loading block, takes the miss path, so it waits for
// the command lock and finds it loaded. A block's data only changes, and a
// dirty sector is only written back, under its drive's command lock, so a
// disk command may read the block without the cache lock. Drives under
// another lock may take a free or clean block for themselves, never one
// with dirty sectors or loading of this lock.

#include "qos/modules/ata.h"
#include "qos/spinlock.h"
#include "drive.h"

#include <cstdint>
#include <optional>

namespace qos::storage {

class BlockCache {
public:
	static constexpr std::uint32_t SECTOR_SIZE = 512;
	static constexpr std::uint32_t SECTORS_PER_BLOCK = 8;	// 4KB: a miss reads this many
	static constexpr std::uint32_t BLOCKS = 256;		// 1MB of sectors

	// Its blocks from the kernel heap; false if there isn't room. Before
	// any other call.
	bool init();

	// As Drive::read / write, through the cache. write() is done
	// when it returns true in the sense that every later read sees it;
	// flush() puts it on the medium.
	bool read(Drive &disk, std::uint64_t lba, std::uint32_t count, void *buffer);
	bool write(Drive &disk, std::uint64_t lba, std::uint32_t count, const void *buffer);

	// Write disk's dirty sectors to it, in the order they were written
	bool write_back(Drive &disk);
	// write_back(), then FLUSH CACHE: everything written is on the medium
	bool flush(Drive &disk);
	// flush(), if disk's command lock is free (from the background, which
	// may run inside a call that holds it); nullopt if it isn't
	std::optional<bool> flush_if_free(Drive &disk);

	// What it did since boot (ata::cache_counters)
	ata::CacheCounters counters() const;

private:
	using SectorMask = std::uint8_t;	// bit i: the block's sector i
	static_assert(SECTORS_PER_BLOCK <= 8 * sizeof(SectorMask));

	struct Block {
		Drive *disk;		// nullptr: free
		std::uint64_t first;	// its first sector (a multiple of SECTORS_PER_BLOCK)
		std::uint32_t last_used;// clock_ at the last use (least recently used goes first)
		SectorMask valid;	// the sectors whose contents are here
		SectorMask dirty;	// of those, the ones newer than the disk
		bool loading;		// the disk is reading into it: its invalid sectors are coming
		std::uint32_t written[SECTORS_PER_BLOCK];	// clock_ at each dirty sector's write (write-back order)
	};
	static constexpr std::uint32_t BLOCK_BYTES = SECTORS_PER_BLOCK * SECTOR_SIZE;

	static std::uint64_t first_of(std::uint64_t lba) { return lba - lba % SECTORS_PER_BLOCK; }
	static SectorMask bit_of(std::uint64_t lba) { return static_cast<SectorMask>(1u << (lba % SECTORS_PER_BLOCK)); }

	// block's sectors (in data_: the blocks themselves stay together, so a
	// walk over them doesn't touch a page per block)
	std::uint8_t *data_of(const Block &block) { return data_ + (&block - blocks_) * BLOCK_BYTES; }

	// The caller holds the cache lock
	Block *find(const Drive &disk, std::uint64_t first);
	std::uint32_t tick() { return ++clock_; }
	bool is_full_of_dirty() const;

	// The caller holds disk's command lock
	// A block for the sectors from first of disk, marked loading, nothing
	// valid; nullptr if no block can be made free
	Block *claim_block(Drive &disk, std::uint64_t first);
	bool read_missed(Drive &disk, std::uint64_t lba, std::uint8_t *out);
	bool write_back_locked(Drive &disk);

	static bool shares_lock(Drive &a, Drive &b);
	// One of counters_ up by amount (on any processor: atomically)
	static void count(std::uint32_t &counter, std::uint32_t amount = 1);

	// Every member initialised (to zero): a global BlockCache is
	// constant-initialised, in .bss, with no constructor to run
	Block *blocks_ = nullptr;	// BLOCKS of them (init())
	std::uint8_t *data_ = nullptr;	// BLOCKS * BLOCK_BYTES (init())
	std::uint32_t clock_ = 0;
	SpinLock cache_lock_;
	ata::CacheCounters counters_ = {};
};

} // namespace qos::storage
