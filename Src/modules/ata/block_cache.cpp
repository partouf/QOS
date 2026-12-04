// The module ata's cache of disk sectors (see block_cache.h)
#include "block_cache.h"
#include "qos/memory.h"

#include <cstdint>

namespace qos::storage {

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
	Block *victim = nullptr;
	for (auto &block : blocks_) {
		if (block.disk == nullptr) {
			victim = &block;
			break;
		}
		if (victim == nullptr || (victim->dirty && !block.dirty)
			|| (victim->dirty == block.dirty && block.last_used < victim->last_used)) {
			victim = &block;
		}
	}
	if (victim->disk != nullptr && victim->dirty && !write_back(*victim->disk)) {
		return nullptr;
	}
	victim->disk = &disk;
	victim->lba = lba;
	victim->dirty = false;
	victim->last_used = tick();
	return victim;
}

bool BlockCache::read(AtaDisk &disk, const std::uint32_t lba, const std::uint32_t count, void *buffer)
{
	if (std::uint64_t{lba} + count > disk.block_count()) {
		return false;
	}
	auto *out = static_cast<std::uint8_t *>(buffer);
	if (count == 1) {
		auto *block = find(disk, lba);
		if (block == nullptr) {
			block = claim_block(disk, lba);
			if (block == nullptr) {
				return false;
			}
			if (!disk.read(lba, 1, block->data)) {
				block->disk = nullptr;
				return false;
			}
		}
		block->last_used = tick();
		memcpy(out, block->data, sizeof(block->data));
		return true;
	}

	if (!disk.read(lba, count, out)) {
		return false;
	}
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
	if (count == 1) {
		auto *block = find(disk, lba);
		if (block == nullptr) {
			block = claim_block(disk, lba);	// no need to read it: all of it is new
			if (block == nullptr) {
				return false;
			}
		}
		memcpy(block->data, in, sizeof(block->data));
		block->dirty = true;
		block->last_written = block->last_used = tick();
		return true;
	}

	// After everything written before it
	if (!write_back(disk)) {
		return false;
	}
	const bool done = disk.write_sectors(lba, count, in);
	for (auto &block : blocks_) {
		if (block.disk == &disk && block.lba >= lba && block.lba - lba < count) {
			memcpy(block.data, in + (block.lba - lba) * sizeof(block.data), sizeof(block.data));
			block.dirty = !done;	// the disk may have only part of it: try again later
			block.last_written = block.last_used = tick();
		}
	}
	return done;
}

bool BlockCache::write_back(AtaDisk &disk)
{
	for (;;) {
		Block *oldest = nullptr;
		for (auto &block : blocks_) {
			if (block.disk == &disk && block.dirty && (oldest == nullptr || block.last_written < oldest->last_written)) {
				oldest = &block;
			}
		}
		if (oldest == nullptr) {
			return true;
		}
		if (!disk.write_sectors(oldest->lba, 1, oldest->data)) {
			return false;	// stays dirty
		}
		oldest->dirty = false;
	}
}

bool BlockCache::flush(AtaDisk &disk)
{
	return write_back(disk) && disk.flush();
}

std::uint32_t BlockCache::cached_count() const
{
	std::uint32_t count = 0;
	for (const auto &block : blocks_) {
		count += block.disk != nullptr;
	}
	return count;
}

std::uint32_t BlockCache::dirty_count() const
{
	std::uint32_t count = 0;
	for (const auto &block : blocks_) {
		count += block.disk != nullptr && block.dirty;
	}
	return count;
}

} // namespace qos::storage
