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
// written back first. Not thread-safe (nothing in QOS runs in parallel
// yet).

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
	std::uint32_t cached_count() const;
	std::uint32_t dirty_count() const;

private:
	struct Block {
		AtaDisk *disk;	// nullptr: free
		std::uint32_t lba;
		std::uint32_t last_used;// clock_ at the last use (least recently used goes first)
		std::uint32_t last_written;// clock_ at the last write (write-back order)
		bool dirty;
		alignas(4) std::uint8_t data[512];
	};

	Block *find(const AtaDisk &disk, std::uint32_t lba);
	// A block for sector lba of disk (not yet filled), nullptr if a dirty
	// victim couldn't be written back
	Block *claim_block(AtaDisk &disk, std::uint32_t lba);
	std::uint32_t tick() { return ++clock_; }

	// No member initialisers: a global BlockCache is zero, in .bss, and
	// needs no constructor to run
	Block blocks_[BLOCKS];
	std::uint32_t clock_;
};

} // namespace qos::storage
