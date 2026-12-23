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
	blocks_ = new (std::nothrow) Block[BLOCKS]{};
	data_ = new (std::nothrow) std::uint8_t[BLOCKS * BLOCK_BYTES];
	return blocks_ != nullptr && data_ != nullptr;
}

BlockCache::Block *BlockCache::find(const Drive &disk, const std::uint64_t first)
{
	for (std::uint32_t i = 0; i < BLOCKS; ++i) {
		if (blocks_[i].disk == &disk && blocks_[i].first == first) {
			return &blocks_[i];
		}
	}
	return nullptr;
}

bool BlockCache::is_full_of_dirty() const
{
	for (std::uint32_t i = 0; i < BLOCKS; ++i) {
		if (blocks_[i].disk == nullptr || blocks_[i].dirty == 0) {
			return false;
		}
	}
	return true;
}

BlockCache::Block *BlockCache::claim_block(Drive &disk, const std::uint64_t first)
{
	for (;;) {
		Drive *to_write_back = nullptr;
		{
			const SpinLock::Hold hold{cache_lock_};
			Block *victim = nullptr;
			for (std::uint32_t i = 0; i < BLOCKS; ++i) {
				auto &block = blocks_[i];
				if (block.disk == nullptr) {
					victim = &block;
					break;
				}
				// not one being loaded; one with dirty sectors only under this command lock
				if (block.loading || (block.dirty != 0 && !shares_lock(*block.disk, disk))) {
					continue;
				}
				const bool is_dirty = block.dirty != 0;
				const bool victim_dirty = victim != nullptr && victim->dirty != 0;
				if (victim == nullptr || (victim_dirty && !is_dirty)
					|| (victim_dirty == is_dirty && block.last_used < victim->last_used)) {
					victim = &block;
				}
			}
			if (victim == nullptr) {
				return nullptr;	// all dirty under other locks, or loading
			}
			if (victim->disk == nullptr || victim->dirty == 0) {
				victim->disk = &disk;
				victim->first = first;
				victim->valid = 0;
				victim->dirty = 0;
				victim->loading = true;
				victim->last_used = tick();
				return victim;
			}
			to_write_back = victim->disk;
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
			block->last_used = tick();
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
		done = disk.read(first + at, end - at, data_of(*block) + at * SECTOR_SIZE);
		for (std::uint32_t i = at; done && i < end; ++i) {
			loaded = static_cast<SectorMask>(loaded | (1u << i));
		}
		at = end;
	}
	if (!done && ((valid | loaded) & bit) == 0) {
		// one bad sector of the block mustn't make the others unreadable
		block_cache::detail::log("read", first, sectors, ": failed, reading the one sector");
		if (disk.read(lba, 1, data_of(*block) + offset)) {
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
			block->disk = nullptr;
		}
		return false;
	}
	block->last_used = tick();
	memcpy(out, data_of(*block) + offset, SECTOR_SIZE);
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
				block->last_used = tick();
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
	for (std::uint32_t i = 0; i < BLOCKS; ++i) {
		auto &block = blocks_[i];
		if (block.disk != &disk || block.valid == 0 || block.first + SECTORS_PER_BLOCK <= lba || block.first >= lba + count) {
			continue;
		}
		for (std::uint32_t at = 0; at < SECTORS_PER_BLOCK; ++at) {
			const auto sector = block.first + at;
			if ((block.valid & (1u << at)) != 0 && sector >= lba && sector < lba + count) {
				memcpy(out + (sector - lba) * SECTOR_SIZE, data_of(block) + at * SECTOR_SIZE, SECTOR_SIZE);
			}
		}
		block.last_used = tick();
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
			block.dirty = static_cast<SectorMask>(block.dirty | bit_of(lba));
			block.written[at] = block.last_used = tick();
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
	for (std::uint32_t i = 0; i < BLOCKS; ++i) {
		auto &block = blocks_[i];
		if (block.disk != &disk || block.first + SECTORS_PER_BLOCK <= lba || block.first >= lba + count) {
			continue;
		}
		for (std::uint32_t at = 0; at < SECTORS_PER_BLOCK; ++at) {
			const auto sector = block.first + at;
			if (sector < lba || sector >= lba + count) {
				continue;
			}
			const auto bit = static_cast<SectorMask>(1u << at);
			memcpy(data_of(block) + at * SECTOR_SIZE, in + (sector - lba) * SECTOR_SIZE, SECTOR_SIZE);
			block.valid = static_cast<SectorMask>(block.valid | bit);
			if (done) {
				block.dirty = static_cast<SectorMask>(block.dirty & ~bit);
			} else {	// the disk may have only part of it: try again later
				block.dirty = static_cast<SectorMask>(block.dirty | bit);
				block.written[at] = tick();
			}
		}
		block.last_used = tick();
	}
	return done;
}

bool BlockCache::write_back_locked(Drive &disk)
{
	for (;;) {
		Block *oldest = nullptr;
		std::uint32_t oldest_at = 0;
		{
			const SpinLock::Hold hold{cache_lock_};
			for (std::uint32_t i = 0; i < BLOCKS; ++i) {
				auto &block = blocks_[i];
				if (block.disk != &disk || block.dirty == 0) {
					continue;
				}
				for (std::uint32_t at = 0; at < SECTORS_PER_BLOCK; ++at) {
					if ((block.dirty & (1u << at)) != 0
						&& (oldest == nullptr || block.written[at] < oldest->written[oldest_at])) {
						oldest = &block;
						oldest_at = at;
					}
				}
			}
		}
		if (oldest == nullptr) {
			return true;
		}
		// without the cache lock: only this command lock's holder changes or
		// writes back this disk's sectors, and other locks leave blocks with
		// dirty ones alone
		if (!disk.write(oldest->first + oldest_at, 1, data_of(*oldest) + oldest_at * SECTOR_SIZE)) {
			block_cache::detail::log("write-back", oldest->first + oldest_at, 1, ": failed");
			return false;	// stays dirty
		}
		count(counters_.write_backs);
		const SpinLock::Hold hold{cache_lock_};
		oldest->dirty = static_cast<SectorMask>(oldest->dirty & ~(1u << oldest_at));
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
