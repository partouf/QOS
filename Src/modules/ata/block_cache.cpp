// The module ata's cache of disk sectors (see block_cache.h). Every disk
// command it sends, and every write it keeps, is logged on COM1
// (debug::log): "ata: write-back sector 139", "ata: read sectors 2463+38"
#include "block_cache.h"
#include "qos/memory.h"
#include "qos/modules/debug.h"
#include "qos/text_line.h"

#include <cstdint>
#include <string_view>

namespace qos::storage::block_cache::detail {

// "ata: WHAT sector LBA" or "ata: WHAT sectors LBA+COUNT", then NOTE
void log(const std::string_view what, const std::uint32_t lba, const std::uint32_t count,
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

SpinLock &BlockCache::channel_lock(const AtaDisk &disk)
{
	return channel_locks_[disk.channel().base == AtaDisk::PRIMARY.base ? 0 : 1];
}

bool BlockCache::is_same_channel(const AtaDisk &a, const AtaDisk &b)
{
	return a.channel().base == b.channel().base;
}

BlockCache::Block *BlockCache::find(const AtaDisk &disk, const std::uint32_t lba)
{
	for (auto &block : blocks_) {
		if (block.disk == &disk && block.lba == lba) {
			return &block;
		}
	}
	return nullptr;
}

BlockCache::Block *BlockCache::claim_block(AtaDisk &disk, const std::uint32_t lba)
{
	for (;;) {
		AtaDisk *to_write_back = nullptr;
		{
			const SpinLock::Hold hold{cache_lock_};
			Block *victim = nullptr;
			for (auto &block : blocks_) {
				if (block.disk == nullptr) {
					victim = &block;
					break;
				}
				// not one being loaded; a dirty one only from this channel
				if (block.loading || (block.dirty && !is_same_channel(*block.disk, disk))) {
					continue;
				}
				if (victim == nullptr || (victim->dirty && !block.dirty)
					|| (victim->dirty == block.dirty && block.last_used < victim->last_used)) {
					victim = &block;
				}
			}
			if (victim == nullptr) {
				return nullptr;	// all dirty on the other channel, or loading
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
		block_cache::detail::log("cache full, writing back for", lba, 1);
		if (!write_back_on_channel(*to_write_back)) {
			return nullptr;
		}
		// its blocks are clean now: look again
	}
}

bool BlockCache::read_missed(AtaDisk &disk, const std::uint32_t lba, std::uint8_t *out)
{
	{
		const SpinLock::Hold hold{cache_lock_};
		auto *block = find(disk, lba);
		if (block != nullptr) {	// loaded while we waited for the channel (none is loading now)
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

bool BlockCache::read(AtaDisk &disk, const std::uint32_t lba, const std::uint32_t count, void *buffer)
{
	if (std::uint64_t{lba} + count > disk.block_count()) {
		return false;
	}
	auto *out = static_cast<std::uint8_t *>(buffer);
	if (count == 1) {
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
			block_cache::detail::log("read", lba, 1, " (from the cache)");	// not under the cache lock
			return true;
		}
		const SpinLock::HoldKeepingInterrupts channel{channel_lock(disk)};
		return read_missed(disk, lba, out);
	}

	const SpinLock::HoldKeepingInterrupts channel{channel_lock(disk)};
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

bool BlockCache::write(AtaDisk &disk, const std::uint32_t lba, const std::uint32_t count, const void *buffer)
{
	if (std::uint64_t{lba} + count > disk.block_count()) {
		return false;
	}
	const auto *in = static_cast<const std::uint8_t *>(buffer);
	const SpinLock::HoldKeepingInterrupts channel{channel_lock(disk)};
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
		block_cache::detail::log("write", lba, 1, " (into the cache)");
		const SpinLock::Hold hold{cache_lock_};
		memcpy(block->data, in, sizeof(block->data));
		block->dirty = true;
		block->loading = false;
		block->last_written = block->last_used = tick();
		return true;
	}

	// After everything written before it
	if (!write_back_on_channel(disk)) {
		return false;
	}
	const bool done = disk.write_sectors(lba, count, in);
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

bool BlockCache::write_back_on_channel(AtaDisk &disk)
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
		// without the cache lock: only this channel's lock holder changes or
		// writes back this disk's blocks, and the other channel leaves dirty ones alone
		if (!disk.write_sectors(oldest->lba, 1, oldest->data)) {
			block_cache::detail::log("write-back", oldest->lba, 1, ": failed");
			return false;	// stays dirty
		}
		block_cache::detail::log("write-back", oldest->lba, 1);
		const SpinLock::Hold hold{cache_lock_};
		oldest->dirty = false;
	}
}

bool BlockCache::write_back(AtaDisk &disk)
{
	const SpinLock::HoldKeepingInterrupts channel{channel_lock(disk)};
	return write_back_on_channel(disk);
}

bool BlockCache::flush(AtaDisk &disk)
{
	const SpinLock::HoldKeepingInterrupts channel{channel_lock(disk)};
	if (!write_back_on_channel(disk)) {
		return false;
	}
	const bool done = disk.flush();
	debug::log(done ? "ata: flush cache\n" : "ata: flush cache: failed\n");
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
