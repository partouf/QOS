#pragma once

// The module ata's cache of disk sectors: a fixed number of 512-byte
// blocks in the module's own memory, shared by all disks (Drive: IDE and
// AHCI alike). Every read and
// write of the module goes through it, so it always has the newest
// contents of a sector and nothing outside it can hold a stale one (other
// modules only ever get copies).
//
//   - read of 1 sector: from the cache; a miss reads it into a block.
//     The table sectors of a file system are read this way, again and
//     again, so they stay in memory.
//   - read of more sectors (file data): straight from the disk into the
//     caller's buffer, then the cached ones copied over it (they may be
//     newer than the disk). Such reads don't fill the cache, so file data
//     doesn't push the tables out.
//   - write of 1 sector: into a block, marked dirty; the disk gets it on
//     write_back()/flush() (the module ata's background flush, a second
//     after the first unflushed write), or when the block is needed for
//     another sector. Once every block is dirty, the writer's disk is
//     written back and flushed at once (so is a disk whose blocks must
//     make room).
//   - write of more sectors: straight to the disk, and cached copies of
//     those sectors are updated (clean).
//
// Write order is kept per disk: a dirty block reaches the disk after
// every block that was written before it, and a direct write (more
// sectors) after every dirty block written before it. So a file system
// that writes data first and the table entry afterwards never leaves an
// entry on the disk that points at data that isn't there yet. The disk's
// own cache may still reorder, until flush().
//
// The least recently used block makes room for a new sector: a free one
// first, then a clean one; if every block is dirty, the victim's disk is
// written back and flushed first (only a disk under the same command lock:
// see below).
//
// Several processors may use it at once. Two locks:
//   - the cache lock, held briefly (interrupts off) for the block table and
//     copying a block's data, never during a disk command. A read of 1
//     cached sector takes only this one, so it doesn't wait for the disk.
//   - the drive's command lock (Drive::command_lock: an IDE channel's, which
//     its two drives share, or an AHCI port's own), held for everything
//     that sends disk commands: a miss, a write, write_back, flush.
//     Interrupts stay on.
// The command lock is taken first. A miss marks its block loading while
// the disk reads into it, without the cache lock; a hit on a loading block
// takes the miss path, so it waits for the command lock and finds it loaded.
// A block's data only changes, and a dirty block is only written back,
// under its drive's command lock, so a disk command may read the block
// without the cache lock. Drives under another lock may take a free or
// clean block for themselves, never a dirty or loading one of this lock.

#include "qos/modules/ata.h"
#include "qos/spinlock.h"
#include "drive.h"

#include <cstdint>
#include <optional>

namespace qos::storage {

class BlockCache {
public:
	static constexpr std::uint32_t BLOCKS = 32;	// 16KB of sectors

	// As Drive::read / write, through the cache. write() is done
	// when it returns true in the sense that every later read sees it;
	// flush() puts it on the medium.
	bool read(Drive &disk, std::uint64_t lba, std::uint32_t count, void *buffer);
	bool write(Drive &disk, std::uint64_t lba, std::uint32_t count, const void *buffer);

	// Write disk's dirty blocks to it, in the order they were written
	bool write_back(Drive &disk);
	// write_back(), then FLUSH CACHE: everything written is on the medium
	bool flush(Drive &disk);
	// flush(), if disk's command lock is free (from the background, which
	// may run inside a call that holds it); nullopt if it isn't
	std::optional<bool> flush_if_free(Drive &disk);

	// Blocks in use / dirty, for testing
	std::uint32_t cached_count();
	std::uint32_t dirty_count();
	// What it did since boot (ata::cache_counters)
	ata::CacheCounters counters() const;

private:
	struct Block {
		Drive *disk;	// nullptr: free
		std::uint64_t lba;
		std::uint32_t last_used;// clock_ at the last use (least recently used goes first)
		std::uint32_t last_written;// clock_ at the last write (write-back order)
		bool dirty;
		bool loading;	// the disk is reading into it: its data isn't there yet
		alignas(4) std::uint8_t data[512];
	};

	// The caller holds the cache lock
	Block *find(const Drive &disk, std::uint64_t lba);
	std::uint32_t tick() { return ++clock_; }

	// The caller holds disk's command lock
	// A block for sector lba of disk, marked loading (not yet filled);
	// nullptr if no block can be made free
	Block *claim_block(Drive &disk, std::uint64_t lba);
	bool read_missed(Drive &disk, std::uint64_t lba, std::uint8_t *out);
	bool write_back_locked(Drive &disk);

	static bool shares_lock(Drive &a, Drive &b);
	// One of counters_ up by amount (on any processor: atomically)
	static void count(std::uint32_t &counter, std::uint32_t amount = 1);

	// Every member initialised (to zero): a global BlockCache is
	// constant-initialised, in .bss, with no constructor to run
	Block blocks_[BLOCKS] = {};
	std::uint32_t clock_ = 0;
	SpinLock cache_lock_;
	ata::CacheCounters counters_ = {};
};

} // namespace qos::storage
