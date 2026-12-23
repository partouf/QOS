#pragma once

// The module ata's cache of disk sectors: blocks of SECTORS_PER_BLOCK
// sectors (a block starts at a multiple of it on the disk) on the kernel
// heap, shared by all disks (Drive: IDE and AHCI alike). It starts with
// one chunk of CHUNK_BLOCKS blocks (8MB) and takes another while it needs
// a block and has none free, up to MOST_CHUNKS (as netstack's receive
// rings grow while a connection fills them); chunks are never given back
// or moved. Every read and write of the module goes through it, so it
// always has the newest contents of a sector and nothing outside it can
// hold a stale one (other modules only ever get copies). Each sector of a
// block is valid (its contents are here) or not, and dirty (newer than
// the disk) or not.
//
//   - read of 1 sector: from the cache; a miss reads the block's sectors
//     that aren't here in one disk command (the sectors after it are
//     mostly read next: a directory, a FAT). The table sectors of a file
//     system are read this way, again and again, so they stay in memory.
//   - read of more sectors (file data): straight from the disk into the
//     caller's buffer, then the cached ones copied over it (they may be
//     newer than the disk). Such reads don't fill the cache, so file data
//     doesn't push the tables out.
//   - write of 1 sector: into its block (not read first: the sector is all
//     new), marked dirty; the disk gets it on write_back()/flush() (the
//     module ata's background flush, a second after the first unflushed
//     write), or when its block is needed for another one. Once every
//     block holds a dirty sector and the cache can't grow, the writer's
//     disk is written back and flushed at once (so is a disk whose blocks
//     must make room).
//   - write of more sectors: straight to the disk, and cached copies of
//     those sectors are updated (clean).
//
// Write order is kept per disk: a dirty sector reaches the disk after
// every sector that was written before it, and a direct write (more
// sectors) after every dirty sector written before it. So a file system
// that writes data first and the table entry afterwards never leaves an
// entry on the disk that points at data that isn't there yet. The dirty
// sectors are kept in a list in the order they were last written, and
// written back from its oldest end. The disk's own cache may still
// reorder, until flush().
//
// Finding a block: a table of buckets by disk and first sector, chained
// through the blocks. Making room: a free block first, then another chunk,
// then the clock (a hand goes round the blocks; one used since the hand
// last passed gets another round, one with dirty sectors is passed over);
// if every block has dirty sectors, a disk's are written back and flushed
// first (only a disk under the same command lock: see below).
//
// Several processors may use it at once. Two locks:
//   - the cache lock, held briefly (interrupts off) for the block table, the
//     dirty list and copying a sector's data, never during a disk command
//     or a heap allocation. A read of 1 cached sector takes only this one,
//     so it doesn't wait for the disk.
//   - the drive's command lock (Drive::command_lock: an IDE channel's, which
//     its two drives share, or an AHCI port's own), held for everything
//     that sends disk commands: a miss, a write, write_back, flush.
//     Interrupts stay on.
// The command lock is taken first. A miss marks its block loading while
// the disk reads into it, without the cache lock; a read of a sector that
// isn't valid takes the miss path, so it waits for the command lock and
// finds it loaded. A block's data only changes, and a dirty sector is only
// written back, under its drive's command lock, so a disk command may read
// the block without the cache lock. Drives under another lock may take a
// free or clean block for themselves, never one with dirty sectors or
// loading of this lock.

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
	static constexpr std::uint32_t CHUNK_BLOCKS = 2048;	// 8MB of sectors per chunk
	// 128MB at most; the 32-bit image's kernel heap is 32MB in all
	static constexpr std::uint32_t MOST_CHUNKS = sizeof(void *) == 8 ? 16 : 1;

	// Its first chunk from the kernel heap; false if there isn't room.
	// Before any other call.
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
	static constexpr std::uint32_t BLOCK_BYTES = SECTORS_PER_BLOCK * SECTOR_SIZE;
	static constexpr std::uint32_t NONE = 0xFFFFFFFF;	// no block, no sector

	struct Block {
		Drive *disk;		// nullptr: free
		std::uint64_t first;	// its first sector (a multiple of SECTORS_PER_BLOCK)
		std::uint32_t index;	// its number in the cache (chunk * CHUNK_BLOCKS + place)
		std::uint32_t next;	// the next in its bucket, or in the free list
		SectorMask valid;	// the sectors whose contents are here
		SectorMask dirty;	// of those, the ones newer than the disk
		bool loading;		// the disk is reading into it: its invalid sectors are coming
		bool is_used;		// used since the clock's hand last passed
	};
	// A dirty sector's place in the dirty list (by block index * SECTORS_PER_BLOCK + sector)
	struct DirtyLink {
		std::uint32_t older;
		std::uint32_t newer;
	};
	struct Chunk {
		Block blocks[CHUNK_BLOCKS];	// together, so walking them touches few pages
		DirtyLink links[CHUNK_BLOCKS * SECTORS_PER_BLOCK];
		alignas(16) std::uint8_t data[CHUNK_BLOCKS * BLOCK_BYTES];
	};

	static std::uint64_t first_of(std::uint64_t lba) { return lba - lba % SECTORS_PER_BLOCK; }
	static SectorMask bit_of(std::uint64_t lba) { return static_cast<SectorMask>(1u << (lba % SECTORS_PER_BLOCK)); }

	Block &block(std::uint32_t index) { return chunks_[index / CHUNK_BLOCKS]->blocks[index % CHUNK_BLOCKS]; }
	std::uint8_t *data_of(const Block &block)
	{
		return chunks_[block.index / CHUNK_BLOCKS]->data + (block.index % CHUNK_BLOCKS) * BLOCK_BYTES;
	}
	DirtyLink &link(std::uint32_t sector)
	{
		const auto index = sector / SECTORS_PER_BLOCK;
		return chunks_[index / CHUNK_BLOCKS]->links[(index % CHUNK_BLOCKS) * SECTORS_PER_BLOCK + sector % SECTORS_PER_BLOCK];
	}

	// The caller holds the cache lock
	std::uint32_t bucket_of(const Drive &disk, std::uint64_t first) const;
	Block *find(const Drive &disk, std::uint64_t first);
	void insert(Block &block);	// into its bucket
	void take_out(Block &block);	// out of its bucket
	void release(Block &block);	// out of its bucket, into the free list
	// at sector of block: dirty now, the newest in the dirty list; clean
	void make_dirty(Block &block, std::uint32_t at);
	void make_clean(Block &block, std::uint32_t at);
	bool is_full_of_dirty() const;

	// The caller holds no cache lock: another chunk and a table of buckets
	// for all, from the heap; false if there is no room (or no more may be)
	bool grow();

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
	Chunk *chunks_[MOST_CHUNKS] = {};
	std::uint32_t chunk_count_ = 0;
	std::uint32_t *buckets_ = nullptr;	// bucket_count_ of them: a block index or NONE
	std::uint32_t bucket_count_ = 0;	// a power of two
	std::uint32_t free_ = NONE;		// the free blocks, through Block::next
	std::uint32_t hand_ = 0;		// the clock's
	std::uint32_t dirty_blocks_ = 0;	// blocks with a dirty sector
	std::uint32_t oldest_ = NONE;		// the dirty list's ends (sector numbers, as DirtyLink)
	std::uint32_t newest_ = NONE;
	bool can_grow_ = true;			// false once a chunk couldn't be had, or MOST_CHUNKS are
	SpinLock cache_lock_;
	ata::CacheCounters counters_ = {};
};

} // namespace qos::storage
