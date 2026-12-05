#pragma once

// The module ata's cache of disk sectors: a fixed number of 512-byte
// blocks in the module's own memory, shared by all disks. Every read and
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
//     write_back()/flush() or when the block is needed for another sector.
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
// written back first (only a disk on the same channel: see below).
//
// Several processors may use it at once. Two locks:
//   - the cache lock, held briefly (interrupts off) for the block table and
//     copying a block's data, never during a disk command. A read of 1
//     cached sector takes only this one, so it doesn't wait for the disk.
//   - a lock per ATA channel (its drives share the registers: one command
//     at a time), held for everything that sends disk commands: a miss, a
//     write, write_back, flush. Interrupts stay on.
// The channel lock is taken first. A miss marks its block loading while
// the disk reads into it, without the cache lock; a hit on a loading block
// takes the miss path, so it waits for the channel and finds it loaded.
// A block's data only changes, and a dirty block is only written back,
// under its disk's channel lock, so a disk command may read the block
// without the cache lock. The other channel may take a free or clean block
// for itself, never a dirty or loading one of this channel.

#include "qos/spinlock.h"
#include "qos/storage/ata_disk.h"

#include <cstdint>

namespace qos::storage {

class BlockCache {
public:
	static constexpr std::uint32_t BLOCKS = 32;	// 16KB of sectors

	// As AtaDisk::read / write_sectors, through the cache. write() is done
	// when it returns true in the sense that every later read sees it;
	// flush() puts it on the medium.
	bool read(AtaDisk &disk, std::uint32_t lba, std::uint32_t count, void *buffer);
	bool write(AtaDisk &disk, std::uint32_t lba, std::uint32_t count, const void *buffer);

	// Write disk's dirty blocks to it, in the order they were written
	bool write_back(AtaDisk &disk);
	// write_back(), then FLUSH CACHE: everything written is on the medium
	bool flush(AtaDisk &disk);

	// Blocks in use / dirty, for testing
	std::uint32_t cached_count();
	std::uint32_t dirty_count();

private:
	struct Block {
		AtaDisk *disk;	// nullptr: free
		std::uint32_t lba;
		std::uint32_t last_used;// clock_ at the last use (least recently used goes first)
		std::uint32_t last_written;// clock_ at the last write (write-back order)
		bool dirty;
		bool loading;	// the disk is reading into it: its data isn't there yet
		alignas(4) std::uint8_t data[512];
	};

	// The caller holds the cache lock
	Block *find(const AtaDisk &disk, std::uint32_t lba);
	std::uint32_t tick() { return ++clock_; }

	// The caller holds disk's channel lock
	// A block for sector lba of disk, marked loading (not yet filled);
	// nullptr if no block can be made free
	Block *claim_block(AtaDisk &disk, std::uint32_t lba);
	bool read_missed(AtaDisk &disk, std::uint32_t lba, std::uint8_t *out);
	bool write_back_on_channel(AtaDisk &disk);

	SpinLock &channel_lock(const AtaDisk &disk);
	static bool is_same_channel(const AtaDisk &a, const AtaDisk &b);

	// Every member initialised (to zero): a global BlockCache is
	// constant-initialised, in .bss, with no constructor to run
	Block blocks_[BLOCKS] = {};
	std::uint32_t clock_ = 0;
	SpinLock cache_lock_;
	SpinLock channel_locks_[2];	// primary, secondary
};

} // namespace qos::storage
