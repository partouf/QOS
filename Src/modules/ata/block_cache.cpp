// The module ata's cache of disk sectors (see block_cache.h). Only failures
// and flushes are logged on COM1 (debug::log): "ata: write-back sector 139:
// failed", "ata: flush cache"; a line per sector halved fs's speed. What
// the cache did is counted instead (counters(), ata::cache_counters).
#include "block_cache.h"
#include "qos/memory.h"
#include "qos/modules/debug.h"
#include "qos/text_line.h"

#include <atomic>
#include <new>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace qos::storage::block_cache::detail {

// "ata: WHAT sector LBA" or "ata: WHAT sectors LBA+COUNT", then NOTE
void log(const std::string_view what, const std::uint64_t lba, const std::uint32_t count,
	const std::string_view note = {})
{
	TextLine line;
	line.add("ata: ").add(what).add(count == 1 ? " sector " : " sectors ").add_number(lba);
	if (count != 1) {
		line.add("+").add_number(count);
	}
	debug::log(line.add(note).add("\n").view());
}

} // namespace qos::storage::block_cache::detail

namespace qos::storage {

bool BlockCache::shares_lock(Drive &a, Drive &b)
{
	return &a.command_lock() == &b.command_lock();
}

void BlockCache::count(std::uint32_t &counter, const std::uint32_t amount)
{
	std::atomic_ref<std::uint32_t>{counter}.fetch_add(amount, std::memory_order_relaxed);
}

ata::CacheCounters BlockCache::counters() const
{
	ata::CacheCounters copy{};
	const std::uint32_t *from = &counters_.cached_reads;
	std::uint32_t *to = &copy.cached_reads;
	for (std::size_t i = 0; i < sizeof(copy) / sizeof(std::uint32_t); ++i) {
		to[i] = std::atomic_ref<const std::uint32_t>{from[i]}.load(std::memory_order_relaxed);
	}
	return copy;
}

bool BlockCache::init()
{
	// a bucket for every block the cache may ever have: never rebuilt
	constexpr std::uint32_t BUCKETS = MOST_CHUNKS * CHUNK_BLOCKS;
	static_assert((BUCKETS & (BUCKETS - 1)) == 0);
	buckets_ = new (std::nothrow) std::uint32_t[BUCKETS];
	if (buckets_ == nullptr) {
		return false;
	}
	for (std::uint32_t i = 0; i < BUCKETS; ++i) {
		buckets_[i] = NONE;
	}
	bucket_count_ = BUCKETS;
	return grow();
}

bool BlockCache::grow()
{
	{
		const SpinLock::Hold hold{cache_lock_};
		if (!can_grow_) {
			return false;
		}
	}
	auto *chunk = new (std::nothrow) Chunk;	// (its blocks are set up below, the rest needn't be)
	bool is_taken = false;
	{
		const SpinLock::Hold hold{cache_lock_};
		if (chunk == nullptr) {
			can_grow_ = false;
		} else if (can_grow_) {	// (another drive's lock may have grown it meanwhile)
			const std::uint32_t base = chunk_count_ * CHUNK_BLOCKS;
			chunks_[chunk_count_++] = chunk;
			for (std::uint32_t i = CHUNK_BLOCKS; i-- > 0;) {
				auto &fresh = chunk->blocks[i];
				fresh = Block{};
				fresh.index = base + i;
				fresh.next = free_;
				free_ = fresh.index;
			}
			can_grow_ = chunk_count_ < MOST_CHUNKS;
			is_taken = true;
		}
	}
	if (chunk != nullptr && !is_taken) {
		delete chunk;
	}
	return is_taken;
}

std::uint32_t BlockCache::bucket_of(const Drive &disk, const std::uint64_t first) const
{
	const std::uint64_t key = (first / SECTORS_PER_BLOCK) ^ (reinterpret_cast<std::uintptr_t>(&disk) >> 4);
	return static_cast<std::uint32_t>((key * 0x9E3779B97F4A7C15ull) >> 32) & (bucket_count_ - 1);
}

BlockCache::Block *BlockCache::find(const Drive &disk, const std::uint64_t first)
{
	for (auto index = buckets_[bucket_of(disk, first)]; index != NONE;) {
		auto &candidate = block(index);
		if (candidate.disk == &disk && candidate.first == first) {
			return &candidate;
		}
		index = candidate.next;
	}
	return nullptr;
}

void BlockCache::insert(Block &block)
{
	auto &head = buckets_[bucket_of(*block.disk, block.first)];
	block.next = head;
	head = block.index;
}

void BlockCache::take_out(Block &block)
{
	auto *at = &buckets_[bucket_of(*block.disk, block.first)];
	while (*at != NONE && *at != block.index) {
		at = &this->block(*at).next;
	}
	if (*at == block.index) {
		*at = block.next;
	}
	block.next = NONE;
}

void BlockCache::release(Block &block)
{
	take_out(block);
	block.disk = nullptr;
	block.valid = 0;
	block.loading = false;
	block.next = free_;
	free_ = block.index;
}

void BlockCache::make_dirty(Block &block, const std::uint32_t at)
{
	const std::uint32_t sector = block.index * SECTORS_PER_BLOCK + at;
	const auto bit = static_cast<SectorMask>(1u << at);
	if ((block.dirty & bit) != 0) {	// written again: to the newest end
		const auto old = link(sector);
		(old.older != NONE ? link(old.older).newer : oldest_) = old.newer;
		(old.newer != NONE ? link(old.newer).older : newest_) = old.older;
	} else if (block.dirty == 0) {
		++dirty_blocks_;
	}
	block.dirty = static_cast<SectorMask>(block.dirty | bit);
	link(sector) = DirtyLink{newest_, NONE};
	(newest_ != NONE ? link(newest_).newer : oldest_) = sector;
	newest_ = sector;
}

void BlockCache::make_clean(Block &block, const std::uint32_t at)
{
	const auto bit = static_cast<SectorMask>(1u << at);
	if ((block.dirty & bit) == 0) {
		return;
	}
	const auto old = link(block.index * SECTORS_PER_BLOCK + at);
	(old.older != NONE ? link(old.older).newer : oldest_) = old.newer;
	(old.newer != NONE ? link(old.newer).older : newest_) = old.older;
	block.dirty = static_cast<SectorMask>(block.dirty & ~bit);
	if (block.dirty == 0) {
		--dirty_blocks_;
	}
}

bool BlockCache::is_full_of_dirty() const
{
	return !can_grow_ && dirty_blocks_ == chunk_count_ * CHUNK_BLOCKS;
}

BlockCache::Block *BlockCache::claim_block(Drive &disk, const std::uint64_t first)
{
	const auto set_up = [&](Block &block) {
		block.disk = &disk;
		block.first = first;
		block.valid = 0;
		block.dirty = 0;
		block.loading = true;
		block.is_used = true;
		insert(block);
		return &block;
	};
	for (;;) {
		Drive *to_write_back = nullptr;
		bool should_grow = false;
		{
			const SpinLock::Hold hold{cache_lock_};
			if (free_ != NONE) {
				auto &fresh = block(free_);
				free_ = fresh.next;
				return set_up(fresh);
			}
			if (can_grow_) {
				should_grow = true;
			} else {
				// the clock, twice round at most: a block used since the
				// hand last passed gets another round; not one being
				// loaded, nor one with dirty sectors
				const std::uint32_t total = chunk_count_ * CHUNK_BLOCKS;
				Block *dirty_one = nullptr;
				for (std::uint32_t step = 0; step < 2 * total; ++step) {
					auto &candidate = block(hand_);
					hand_ = (hand_ + 1) % total;
					if (candidate.loading) {
						continue;
					}
					if (candidate.dirty != 0) {
						if (dirty_one == nullptr && shares_lock(*candidate.disk, disk)) {
							dirty_one = &candidate;
						}
						continue;
					}
					if (candidate.is_used) {
						candidate.is_used = false;
						continue;
					}
					take_out(candidate);
					return set_up(candidate);
				}
				if (dirty_one == nullptr) {
					return nullptr;	// all dirty under other locks, or loading
				}
				to_write_back = dirty_one->disk;
			}
		}
		if (should_grow) {
			static_cast<void>(grow());	// (when it can't, the next round takes the clock)
			continue;
		}
		block_cache::detail::log("cache full, writing back and flushing for", first, 1);
		count(counters_.flushes);
		count(counters_.full_flushes);
		if (!write_back_locked(*to_write_back) || !to_write_back->flush()) {
			return nullptr;
		}
		// its blocks are clean now: look again
	}
}

bool BlockCache::read_missed(Drive &disk, const std::uint64_t lba, std::uint8_t *out)
{
	const auto first = first_of(lba);
	const auto bit = bit_of(lba);
	const auto offset = (lba - first) * SECTOR_SIZE;
	Block *block = nullptr;
	{
		const SpinLock::Hold hold{cache_lock_};
		block = find(disk, first);
		if (block != nullptr && (block->valid & bit) != 0) {	// loaded while we waited for the command lock
			count(counters_.hits);
			block->is_used = true;
			memcpy(out, data_of(*block) + offset, SECTOR_SIZE);
			return true;
		}
		if (block != nullptr) {
			block->loading = true;	// (no other drive takes it meanwhile)
		}
	}
	if (block == nullptr) {
		block = claim_block(disk, first);
		if (block == nullptr) {
			return false;
		}
	}
	// the block's sectors that aren't here yet, a disk command per run of
	// them (mostly the whole block at once); valid only changes under this
	// command lock, and its sectors aren't touched
	const std::uint64_t available = disk.sectors() - first;
	const std::uint32_t sectors = available < SECTORS_PER_BLOCK ? static_cast<std::uint32_t>(available) : SECTORS_PER_BLOCK;
	const SectorMask valid = block->valid;
	auto *data = data_of(*block);
	SectorMask loaded = 0;
	bool done = true;
	for (std::uint32_t at = 0; at < sectors && done;) {
		if ((valid & (1u << at)) != 0) {
			++at;
			continue;
		}
		std::uint32_t end = at;
		while (end < sectors && (valid & (1u << end)) == 0) {
			++end;
		}
		done = disk.read(first + at, end - at, data + at * SECTOR_SIZE);
		for (std::uint32_t i = at; done && i < end; ++i) {
			loaded = static_cast<SectorMask>(loaded | (1u << i));
		}
		at = end;
	}
	if (!done && ((valid | loaded) & bit) == 0) {
		// one bad sector of the block mustn't make the others unreadable
		block_cache::detail::log("read", first, sectors, ": failed, reading the one sector");
		if (disk.read(lba, 1, data + offset)) {
			loaded = static_cast<SectorMask>(loaded | bit);
		}
	}
	count(counters_.misses);
	const SpinLock::Hold hold{cache_lock_};
	block->loading = false;
	block->valid = static_cast<SectorMask>(block->valid | loaded);
	if ((block->valid & bit) == 0) {
		block_cache::detail::log("read", lba, 1, ": failed");
		if (block->valid == 0) {
			release(*block);
		}
		return false;
	}
	block->is_used = true;
	memcpy(out, data + offset, SECTOR_SIZE);
	return true;
}

bool BlockCache::read(Drive &disk, const std::uint64_t lba, const std::uint32_t count, void *buffer)
{
	if (std::uint64_t{lba} + count > disk.sectors()) {
		return false;
	}
	auto *out = static_cast<std::uint8_t *>(buffer);
	if (count == 1) {
		BlockCache::count(counters_.cached_reads);
		bool is_cached = false;
		{
			const SpinLock::Hold hold{cache_lock_};
			auto *block = find(disk, first_of(lba));
			if (block != nullptr && (block->valid & bit_of(lba)) != 0) {
				block->is_used = true;
				memcpy(out, data_of(*block) + (lba - block->first) * SECTOR_SIZE, SECTOR_SIZE);
				is_cached = true;
			}
		}
		if (is_cached) {
			BlockCache::count(counters_.hits);
			return true;
		}
		const SpinLock::HoldKeepingInterrupts command{disk.command_lock()};
		return read_missed(disk, lba, out);
	}

	BlockCache::count(counters_.direct_reads);
	BlockCache::count(counters_.direct_read_sectors, count);
	const SpinLock::HoldKeepingInterrupts command{disk.command_lock()};
	if (!disk.read(lba, count, out)) {
		block_cache::detail::log("read", lba, count, ": failed");
		return false;
	}
	// the cached sectors may be newer than the disk
	const SpinLock::Hold hold{cache_lock_};
	for (auto first = first_of(lba); first < lba + count; first += SECTORS_PER_BLOCK) {
		auto *block = find(disk, first);
		if (block == nullptr || block->valid == 0) {
			continue;
		}
		for (std::uint32_t at = 0; at < SECTORS_PER_BLOCK; ++at) {
			const auto sector = first + at;
			if ((block->valid & (1u << at)) != 0 && sector >= lba && sector < lba + count) {
				memcpy(out + (sector - lba) * SECTOR_SIZE, data_of(*block) + at * SECTOR_SIZE, SECTOR_SIZE);
			}
		}
	}
	return true;
}

bool BlockCache::write(Drive &disk, const std::uint64_t lba, const std::uint32_t count, const void *buffer)
{
	if (std::uint64_t{lba} + count > disk.sectors()) {
		return false;
	}
	const auto *in = static_cast<const std::uint8_t *>(buffer);
	const SpinLock::HoldKeepingInterrupts command{disk.command_lock()};
	if (count == 1) {
		BlockCache::count(counters_.cached_writes);
		const auto first = first_of(lba);
		const auto at = static_cast<std::uint32_t>(lba - first);
		// (the cache lock held) the sector into block: no need to read it
		// first, all of it is new
		const auto put = [&](Block &block) {
			memcpy(data_of(block) + at * SECTOR_SIZE, in, SECTOR_SIZE);
			block.valid = static_cast<SectorMask>(block.valid | bit_of(lba));
			block.is_used = true;
			make_dirty(block, at);
			return is_full_of_dirty();	// then on the medium at once, not later
		};
		bool is_full = false;
		bool is_put = false;
		{
			const SpinLock::Hold hold{cache_lock_};
			if (auto *block = find(disk, first)) {	// found and written in one hold: no other drive takes it meanwhile
				is_full = put(*block);
				is_put = true;
			}
		}
		if (!is_put) {
			auto *block = claim_block(disk, first);
			if (block == nullptr) {
				return false;
			}
			const SpinLock::Hold hold{cache_lock_};
			is_full = put(*block);
			block->loading = false;
		}
		if (is_full) {
			BlockCache::count(counters_.flushes);
			BlockCache::count(counters_.full_flushes);
			block_cache::detail::log("cache full of dirty blocks, flushing after", lba, 1);
			return write_back_locked(disk) && disk.flush();
		}
		return true;
	}

	// After everything written before it
	if (!write_back_locked(disk)) {
		return false;
	}
	BlockCache::count(counters_.direct_writes);
	BlockCache::count(counters_.direct_write_sectors, count);
	const bool done = disk.write(lba, count, in);
	if (!done) {
		block_cache::detail::log("write", lba, count, ": failed");
	}
	const SpinLock::Hold hold{cache_lock_};
	for (auto first = first_of(lba); first < lba + count; first += SECTORS_PER_BLOCK) {
		auto *block = find(disk, first);
		if (block == nullptr) {
			continue;
		}
		for (std::uint32_t at = 0; at < SECTORS_PER_BLOCK; ++at) {
			const auto sector = first + at;
			if (sector < lba || sector >= lba + count) {
				continue;
			}
			memcpy(data_of(*block) + at * SECTOR_SIZE, in + (sector - lba) * SECTOR_SIZE, SECTOR_SIZE);
			block->valid = static_cast<SectorMask>(block->valid | (1u << at));
			if (done) {
				make_clean(*block, at);
			} else {
				make_dirty(*block, at);	// the disk may have only part of it: try again later
			}
		}
	}
	return done;
}

bool BlockCache::write_back_locked(Drive &disk)
{
	for (;;) {
		Block *oldest = nullptr;
		std::uint32_t at = 0;
		{
			const SpinLock::Hold hold{cache_lock_};
			for (auto sector = oldest_; sector != NONE; sector = link(sector).newer) {
				auto &candidate = block(sector / SECTORS_PER_BLOCK);
				if (candidate.disk == &disk) {
					oldest = &candidate;
					at = sector % SECTORS_PER_BLOCK;
					break;
				}
			}
		}
		if (oldest == nullptr) {
			return true;
		}
		// without the cache lock: only this command lock's holder changes or
		// writes back this disk's sectors, and other locks leave blocks with
		// dirty ones alone
		if (!disk.write(oldest->first + at, 1, data_of(*oldest) + at * SECTOR_SIZE)) {
			block_cache::detail::log("write-back", oldest->first + at, 1, ": failed");
			return false;	// stays dirty
		}
		count(counters_.write_backs);
		const SpinLock::Hold hold{cache_lock_};
		make_clean(*oldest, at);
	}
}

bool BlockCache::write_back(Drive &disk)
{
	const SpinLock::HoldKeepingInterrupts command{disk.command_lock()};
	return write_back_locked(disk);
}

bool BlockCache::flush(Drive &disk)
{
	const SpinLock::HoldKeepingInterrupts command{disk.command_lock()};
	if (!write_back_locked(disk)) {
		return false;
	}
	count(counters_.flushes);
	const bool done = disk.flush();
	debug::log(done ? "ata: flush cache\n" : "ata: flush cache: failed\n");
	return done;
}

std::optional<bool> BlockCache::flush_if_free(Drive &disk)
{
	if (!disk.command_lock().try_lock()) {
		return std::nullopt;
	}
	bool done = write_back_locked(disk);
	if (done) {
		count(counters_.flushes);
		done = disk.flush();
	}
	disk.command_lock().unlock();
	debug::log(done ? "ata: flush cache (delayed)\n" : "ata: flush cache (delayed): failed\n");
	return done;
}

} // namespace qos::storage
