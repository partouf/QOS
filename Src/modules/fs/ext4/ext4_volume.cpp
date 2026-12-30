// An ext4 volume and its running transaction (ext4_volume.h)
#include "ext4/ext4_volume.h"

#include "ext4/ext4_bits.h"
#include "ext4/ext4_checksums.h"
#include "ext4/ext4_device.h"
#include "ext4/ext4_structures.h"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <span>
#include <string_view>
#include <utility>

namespace fs::ext4::detail {

constexpr std::uint32_t KNOWN_FEATURES = incompatible::FILE_TYPE | incompatible::RECOVER | incompatible::EXTENTS
	| incompatible::WIDE | incompatible::FLEXIBLE_GROUPS | incompatible::CHECKSUM_SEED;
// Those that a volume may have and still be changed
constexpr std::uint32_t KNOWN_TO_WRITE = read_only_compatible::SPARSE_SUPERBLOCKS | read_only_compatible::LARGE_FILES
	| read_only_compatible::HUGE_FILES | read_only_compatible::MANY_SUBDIRECTORIES | read_only_compatible::EXTRA_INODE_SIZE
	| read_only_compatible::METADATA_CHECKSUMS;

constexpr std::uint32_t MOST_LOG_BLOCK_SIZE = 6;	// 64KB, the format's largest
constexpr std::uint32_t DESCRIPTOR_SIZE = 32;		// without WIDE
constexpr std::uint32_t BYTES_AT_ONCE = 4 * 1024 * 1024;	// in a transaction, whatever the journal's size

} // namespace fs::ext4::detail

namespace fs::ext4 {

Refusal Volume::open(Device &device, const std::uint64_t sectors, const bool may_be_written)
{
	const auto refusal = open_as_it_is(device, sectors);
	const bool is_to_replay = refusal == Refusal::NEEDS_RECOVERY;
	// (cut off between two commits: nothing to replay, but still marked)
	const bool is_to_recover = is_to_replay || (refusal == Refusal::NONE && was_cut_off_ && read_only_reason_.empty());
	if (!is_to_recover || !may_be_written || !recover(is_to_replay)) {
		return refusal;
	}
	has_been_replayed_ = is_to_replay;
	return open_as_it_is(device, sectors);	// anything may have changed, the superblock too
}

// The journal is emptied and the mark taken away last: cut off before that,
// all of this is done again
bool Volume::recover(const bool is_to_replay)
{
	if (is_to_replay && (!journal_.is_to_replay() || !journal_.replay(layout_.blocks) || !blocks_.flush())) {
		return false;
	}
	return count_free() && blocks_.flush() && (!is_to_replay || (journal_.clear() && blocks_.flush())) && mark(false) && blocks_.flush();
}

// The superblock's numbers of free blocks and inodes, which Linux doesn't
// keep up in the journal, from the groups'
bool Volume::count_free()
{
	std::uint64_t blocks = 0;
	std::uint32_t inodes = 0;
	for (std::uint32_t number = 0; number < layout_.groups; ++number) {
		GroupDescriptor descriptor;
		if (!group(number, descriptor)) {
			return false;
		}
		blocks += descriptor.free_blocks();
		inodes += descriptor.free_inodes();
	}
	Superblock superblock;
	const auto record = std::as_writable_bytes(std::span{&superblock, 1});
	if (!blocks_.read_part(layout_.superblock_block(), layout_.superblock_offset(), record)) {
		return false;
	}
	superblock.free_blocks_low = static_cast<std::uint32_t>(blocks);
	if ((superblock.incompatible & incompatible::WIDE) != 0) {
		superblock.free_blocks_high = static_cast<std::uint32_t>(blocks >> 32);
	}
	superblock.free_inodes = inodes;
	if (layout_.has_checksums) {
		checksums::seal_superblock(record);
	}
	return blocks_.write_part(layout_.superblock_block(), layout_.superblock_offset(), record);
}

Refusal Volume::open_as_it_is(Device &device, const std::uint64_t sectors)
{
	constexpr std::uint32_t SUPERBLOCK_SECTORS = sizeof(Superblock) / SECTOR_SIZE;
	constexpr std::uint32_t SUPERBLOCK_AT = SUPERBLOCK_OFFSET / SECTOR_SIZE;
	Superblock superblock;
	const auto record = std::as_writable_bytes(std::span{&superblock, 1});
	if (sectors < SUPERBLOCK_AT + SUPERBLOCK_SECTORS || !device.read(SUPERBLOCK_AT, record)) {
		return Refusal::NO_SUPERBLOCK;
	}
	if (superblock.magic != SUPERBLOCK_MAGIC) {
		return Refusal::NO_SUPERBLOCK;
	}
	if (superblock.revision == 0 || (superblock.incompatible & ~detail::KNOWN_FEATURES) != 0
		|| (superblock.incompatible & incompatible::EXTENTS) == 0 || (superblock.incompatible & incompatible::FILE_TYPE) == 0) {
		return Refusal::NOT_SUPPORTED;
	}
	layout_.has_checksums = (superblock.read_only_compatible & read_only_compatible::METADATA_CHECKSUMS) != 0;
	if (layout_.has_checksums && checksums::of_superblock(record) != superblock.checksum) {
		return Refusal::DAMAGED;
	}
	if (const auto refusal = take_layout(superblock, sectors); refusal != Refusal::NONE) {
		return refusal;
	}
	blocks_ = Blocks{device, layout_.block_size};
	was_cut_off_ = (superblock.incompatible & incompatible::RECOVER) != 0;
	has_journal_ = (superblock.compatible & compatible::JOURNAL) != 0;
	journal_ = Journal{};
	auto journal = Journal::State::UNKNOWN;
	if (has_journal_ && superblock.journal_inode != 0 && superblock.journal_device == 0) {
		journal = journal_.open(*this, superblock.journal_inode, blocks_);
	}
	if (was_cut_off_ && journal != Journal::State::EMPTY) {
		return Refusal::NEEDS_RECOVERY;
	}
	read_only_reason_ = reason_not_to_write(superblock);
	Node root;
	return node(ROOT_INODE, root) && root.is_directory() ? Refusal::NONE : Refusal::DAMAGED;
}

Refusal Volume::take_layout(const Superblock &superblock, const std::uint64_t sectors)
{
	const bool is_wide = (superblock.incompatible & incompatible::WIDE) != 0;
	if (superblock.log_block_size > detail::MOST_LOG_BLOCK_SIZE) {
		return Refusal::DAMAGED;
	}
	auto &layout = layout_;
	layout.block_size = 1024u << superblock.log_block_size;
	layout.blocks = wide(is_wide ? superblock.blocks_high : 0, superblock.blocks_low);
	free_blocks_ = wide(is_wide ? superblock.free_blocks_high : 0, superblock.free_blocks_low);
	layout.first_data_block = superblock.first_data_block;
	layout.blocks_per_group = superblock.blocks_per_group;
	layout.inodes = superblock.inodes;
	layout.inodes_per_group = superblock.inodes_per_group;
	layout.inode_size = superblock.inode_size;
	layout.descriptor_size = is_wide ? superblock.descriptor_size : detail::DESCRIPTOR_SIZE;
	layout.seed = checksums::volume_seed(superblock);
	std::copy(std::begin(superblock.label), std::end(superblock.label), label_);
	if (layout.first_data_block >= layout.blocks || free_blocks_ > layout.blocks
		|| layout.blocks_per_group == 0 || layout.blocks_per_group > layout.block_size * 8
		|| layout.inodes_per_group == 0 || layout.inodes_per_group > layout.block_size * 8 || layout.inodes < ROOT_INODE
		|| layout.inode_size < INODE_BASE || layout.inode_size > layout.block_size || !std::has_single_bit(layout.inode_size)
		|| layout.descriptor_size < (is_wide ? sizeof(GroupDescriptor) : detail::DESCRIPTOR_SIZE)
		|| layout.descriptor_size > MOST_DESCRIPTOR_SIZE || !std::has_single_bit(layout.descriptor_size)) {
		return Refusal::DAMAGED;
	}
	const auto groups = (layout.blocks - layout.first_data_block + layout.blocks_per_group - 1) / layout.blocks_per_group;
	if ((layout.inodes - 1) / layout.inodes_per_group >= groups || groups > 0xFFFFFFFF) {
		return Refusal::DAMAGED;
	}
	layout.groups = static_cast<std::uint32_t>(groups);

	layout.first_inode = superblock.first_inode;
	layout.extra_size = layout.inode_size > INODE_BASE
		? std::max<std::uint16_t>(superblock.wanted_extra_size, sizeof(Inode) - INODE_BASE) : std::uint16_t{0};
	layout.reserved_descriptor_blocks = superblock.reserved_descriptor_blocks;
	layout.has_sparse_superblocks = (superblock.read_only_compatible & read_only_compatible::SPARSE_SUPERBLOCKS) != 0;
	layout.has_hashed_directories = (superblock.compatible & compatible::HASHED_DIRECTORIES) != 0;
	layout.has_many_subdirectories = (superblock.read_only_compatible & read_only_compatible::MANY_SUBDIRECTORIES) != 0;
	layout.is_hash_unsigned = (superblock.flags & UNSIGNED_HASH) != 0;
	layout.hash_version = superblock.hash_version;
	std::copy(std::begin(superblock.hash_seed), std::end(superblock.hash_seed), layout.hash_seed.begin());
	return layout.blocks > sectors / (layout.block_size / SECTOR_SIZE) ? Refusal::PAST_THE_END : Refusal::NONE;
}

std::string_view Volume::reason_not_to_write(const Superblock &superblock) const
{
	if ((superblock.read_only_compatible & ~detail::KNOWN_TO_WRITE) != 0
		|| (superblock.compatible & compatible::SPARSE_SUPERBLOCKS_2) != 0
		|| layout_.first_inode <= ROOT_INODE || layout_.first_inode > layout_.inodes
		|| (layout_.inode_size > INODE_BASE && layout_.extra_size > layout_.inode_size - INODE_BASE)) {
		return "features fs can't write";
	}
	if ((superblock.state & STATE_ERRORS) != 0 || (superblock.state & STATE_CLEAN) == 0) {
		return "errors on it, or it wasn't unmounted: check it (e2fsck)";
	}
	if (superblock.last_orphan != 0) {
		return "deleted files on it still to be cleared (Linux does when it mounts it)";
	}
	return has_journal_ && !journal_.can_be_written() ? "a journal fs can't write" : "";
}

std::string_view Volume::label() const
{
	return {label_, static_cast<std::size_t>(std::find(std::begin(label_), std::end(label_), '\0') - label_)};
}

bool Volume::read_blocks(const std::uint64_t first, const std::uint32_t count, const std::span<std::byte> out)
{
	return are_in_volume(first, count) && blocks_.read(first, out);
}

bool Volume::read_part(const std::uint64_t block, const std::uint32_t offset, const std::span<std::byte> out)
{
	return are_in_volume(block, 1) && blocks_.read_part(block, offset, out);
}

bool Volume::read_metadata(const std::uint64_t block, const std::uint32_t offset, const std::span<std::byte> out)
{
	if (const auto changed = running_.find(block); changed != running_.end()) {
		std::memcpy(out.data(), changed->second.get() + offset, out.size());
		return true;
	}
	return read_part(block, offset, out);
}

std::size_t Volume::capacity() const
{
	const std::size_t most = detail::BYTES_AT_ONCE / layout_.block_size;
	return has_journal_ ? std::min<std::size_t>(most, journal_.capacity()) : most;
}

bool Volume::merge(ChangedBlocks &&changed, GroupBits &&freed, const std::int64_t free_blocks, const std::uint32_t now)
{
	const auto is_new = [&](const auto &item) { return !running_.contains(item.first); };
	const auto added = static_cast<std::size_t>(std::count_if(changed.begin(), changed.end(), is_new));
	if (has_failed_ || changed.size() > capacity()) {
		return false;
	}
	if (has_changes() && running_.size() + added > capacity() && !commit(now)) {
		return false;
	}
	lock_.lock();
	if (is_placed_) {
		running_.clear();
		freed_.clear();
		is_placed_ = false;
	}
	for (auto &[number, block] : changed) {
		running_.insert_or_assign(number, std::move(block));
	}
	for (auto &[group, blocks] : freed) {
		auto &there = freed_[group];
		if (there == nullptr) {
			there = std::move(blocks);
			continue;
		}
		bits::add(bytes_of(there), bytes_of(blocks));
	}
	free_blocks_ += static_cast<std::uint64_t>(free_blocks);
	lock_.unlock();
	return true;
}

bool Volume::mark(const bool is_in_use)
{
	Superblock superblock;
	const auto record = std::as_writable_bytes(std::span{&superblock, 1});
	if (!blocks_.read_part(layout_.superblock_block(), layout_.superblock_offset(), record)) {
		return false;
	}
	if (has_journal_) {
		superblock.incompatible = is_in_use ? superblock.incompatible | incompatible::RECOVER
			: superblock.incompatible & ~incompatible::RECOVER;
	} else {
		superblock.state = static_cast<std::uint16_t>(is_in_use ? superblock.state & ~STATE_CLEAN : superblock.state | STATE_CLEAN);
	}
	if (layout_.has_checksums) {
		checksums::seal_superblock(record);
	}
	if (!blocks_.write_part(layout_.superblock_block(), layout_.superblock_offset(), record)) {
		return false;
	}
	is_marked_ = is_in_use;
	return true;
}

bool Volume::put_in_place()
{
	Gathering place{blocks_, layout_.block_size};
	for (const auto &[number, block] : running_) {
		if (!place.add(number, bytes_of(block))) {
			return false;
		}
	}
	return place.finish() && blocks_.flush();
}

// The order matters: the volume's mark comes before all else (Linux wipes a
// journal it doesn't expect anything in); files' new contents (written already) and the journal
// are on the medium before the commit block, that before anything goes in
// place, and all of it in place before the journal is emptied
bool Volume::commit(const std::uint32_t now)
{
	if (!has_changes()) {
		return true;
	}
	has_failed_ = true;	// until all of it is done
	if (!is_marked_ && (!mark(true) || !blocks_.flush())) {
		return false;
	}
	if (has_journal_) {
		if (!journal_.begin(running_) || !blocks_.flush() || !journal_.finish(now) || !blocks_.flush()) {
			return false;
		}
	} else if (!blocks_.flush()) {
		return false;
	}
	if (!put_in_place()) {
		return false;
	}
	if (has_journal_ && (!journal_.clear() || !blocks_.flush())) {
		return false;
	}
	has_failed_ = false;
	// Readers may be on another processor, or further down this one's stack:
	// not waited for, the next change drops it then
	const bool is_alone = lock_.try_lock();
	is_placed_ = true;
	if (is_alone) {
		running_.clear();
		freed_.clear();
		is_placed_ = false;
		lock_.unlock();
	}
	return true;
}

bool Volume::close(const std::uint32_t now)
{
	return commit(now) && (!is_marked_ || (mark(false) && blocks_.flush()));
}

} // namespace fs::ext4
