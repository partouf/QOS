// The module ata's cache of disk sectors (see block_cache.h). Every disk
// command it sends, and every write it keeps, is logged on COM1
// (debug::log): "ata: write-back sector 139", "ata: read sectors 2463+38"
#include "block_cache.h"
#include "qos/memory.h"
#include "qos/modules/debug.h"
#include "qos/text_line.h"

#include <atomic>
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

BlockCache::Block *BlockCache::find(const Drive &disk, const std::uint64_t lba)
{
	for (auto &block : blocks_) {
		if (block.disk == &disk && block.lba == lba) {
			return &block;
		}
	}
	return nullptr;
}

BlockCache::Block *BlockCache::claim_block(Drive &disk, const std::uint64_t lba)
{
	for (;;) {
		Drive *to_write_back = nullptr;
		{
			const SpinLock::Hold hold{cache_lock_};
			Block *victim = nullptr;
			for (auto &block : blocks_) {
				if (block.disk == nullptr) {
					victim = &block;
					break;
				}
				// not one being loaded; a dirty one only under this command lock
				if (block.loading || (block.dirty && !shares_lock(*block.disk, disk))) {
					continue;
				}
				if (victim == nullptr || (victim->dirty && !block.dirty)
					|| (victim->dirty == block.dirty && block.last_used < victim->last_used)) {
					victim = &block;
				}
			}
			if (victim == nullptr) {
				return nullptr;	// all dirty under other locks, or loading
			}
			if (victim->disk == nullptr || !victim->dirty) {
				victim->disk = &disk;
				victim->lba = lba;
				victim->dirty = false;
				victim->loading = true;
				victim->last_used = tick();
				return victim;
			}
			to_write_back = victim->disk;
		}
		block_cache::detail::log("cache full, writing back and flushing for", lba, 1);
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
	{
		const SpinLock::Hold hold{cache_lock_};
		auto *block = find(disk, lba);
		if (block != nullptr) {	// loaded while we waited for the command lock (none is loading now)
			count(counters_.hits);
			block->last_used = tick();
			memcpy(out, block->data, sizeof(block->data));
			return true;
		}
	}
	auto *block = claim_block(disk, lba);
	if (block == nullptr) {
		return false;
	}
	const bool done = disk.read(lba, 1, block->data);
	count(counters_.misses);
	block_cache::detail::log("read", lba, 1, done ? " (missed the cache)" : " (missed the cache): failed");
	const SpinLock::Hold hold{cache_lock_};
	block->loading = false;
	if (!done) {
		block->disk = nullptr;
		return false;
	}
	block->last_used = tick();
	memcpy(out, block->data, sizeof(block->data));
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
			auto *block = find(disk, lba);
			if (block != nullptr && !block->loading) {
				block->last_used = tick();
				memcpy(out, block->data, sizeof(block->data));
				is_cached = true;
			}
		}
		if (is_cached) {
			BlockCache::count(counters_.hits);
			return true;	// not logged: a file read or written a line at a time hits the same sectors thousands of times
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
	block_cache::detail::log("read", lba, count);
	const SpinLock::Hold hold{cache_lock_};
	for (auto &block : blocks_) {
		if (block.disk == &disk && block.lba >= lba && block.lba - lba < count) {
			memcpy(out + (block.lba - lba) * sizeof(block.data), block.data, sizeof(block.data));
			block.last_used = tick();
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
		Block *block;
		{
			const SpinLock::Hold hold{cache_lock_};
			block = find(disk, lba);
		}
		if (block == nullptr) {
			block = claim_block(disk, lba);	// no need to read it: all of it is new
			if (block == nullptr) {
				return false;
			}
		}
		BlockCache::count(counters_.cached_writes);
		block_cache::detail::log("write", lba, 1, " (into the cache)");
		bool is_full = true;	// of dirty blocks: then on the medium at once, not later
		{
			const SpinLock::Hold hold{cache_lock_};
			memcpy(block->data, in, sizeof(block->data));
			block->dirty = true;
			block->loading = false;
			block->last_written = block->last_used = tick();
			for (const auto &each : blocks_) {
				is_full = is_full && each.disk != nullptr && each.dirty;
			}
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
	block_cache::detail::log("write", lba, count, done ? "" : ": failed");
	const SpinLock::Hold hold{cache_lock_};
	for (auto &block : blocks_) {
		if (block.disk == &disk && block.lba >= lba && block.lba - lba < count) {
			memcpy(block.data, in + (block.lba - lba) * sizeof(block.data), sizeof(block.data));
			block.dirty = !done;	// the disk may have only part of it: try again later
			block.last_written = block.last_used = tick();
		}
	}
	return done;
}

bool BlockCache::write_back_locked(Drive &disk)
{
	for (;;) {
		Block *oldest = nullptr;
		{
			const SpinLock::Hold hold{cache_lock_};
			for (auto &block : blocks_) {
				if (block.disk == &disk && block.dirty
					&& (oldest == nullptr || block.last_written < oldest->last_written)) {
					oldest = &block;
				}
			}
		}
		if (oldest == nullptr) {
			return true;
		}
		// without the cache lock: only this command lock's holder changes or
		// writes back this disk's blocks, and other locks leave dirty ones alone
		if (!disk.write(oldest->lba, 1, oldest->data)) {
			block_cache::detail::log("write-back", oldest->lba, 1, ": failed");
			return false;	// stays dirty
		}
		count(counters_.write_backs);
		block_cache::detail::log("write-back", oldest->lba, 1);
		const SpinLock::Hold hold{cache_lock_};
		oldest->dirty = false;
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

std::uint32_t BlockCache::cached_count()
{
	const SpinLock::Hold hold{cache_lock_};
	std::uint32_t count = 0;
	for (const auto &block : blocks_) {
		count += block.disk != nullptr;
	}
	return count;
}

std::uint32_t BlockCache::dirty_count()
{
	const SpinLock::Hold hold{cache_lock_};
	std::uint32_t count = 0;
	for (const auto &block : blocks_) {
		count += block.disk != nullptr && block.dirty;
	}
	return count;
}

} // namespace qos::storage
