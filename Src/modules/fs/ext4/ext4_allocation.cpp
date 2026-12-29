// The free blocks and inodes of an ext4 volume, for a change to it
// (ext4_change.h)
#include "ext4/ext4_change.h"

#include "ext4/ext4_checksums.h"
#include "ext4/ext4_reader.h"
#include "ext4/ext4_structures.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

namespace fs::ext4::detail {

constexpr std::uint32_t GOOD_RUN = 64;	// blocks: enough to go to another group for

bool has_bit(const std::span<const std::byte> bits, const std::uint32_t bit)
{
	return (bits[bit / 8] & std::byte{1} << (bit % 8)) != std::byte{};
}

void set_bit(const std::span<std::byte> bits, const std::uint32_t bit)
{
	bits[bit / 8] |= std::byte{1} << (bit % 8);
}

void clear_bit(const std::span<std::byte> bits, const std::uint32_t bit)
{
	bits[bit / 8] &= ~(std::byte{1} << (bit % 8));
}

std::uint32_t clear_bits_in(const std::span<const std::byte> bits, const std::uint32_t count)
{
	// (not std::popcount: a module has no libgcc for it)
	std::uint32_t clear = 0;
	for (std::uint32_t bit = 0; bit < count;) {
		if (bit % 8 == 0 && count - bit >= 8 && (bits[bit / 8] == std::byte{} || bits[bit / 8] == std::byte{0xFF})) {
			clear += bits[bit / 8] == std::byte{} ? 8 : 0;
			bit += 8;
			continue;
		}
		clear += has_bit(bits, bit) ? 0 : 1;
		++bit;
	}
	return clear;
}

struct FreeRun {
	std::uint32_t start = 0;
	std::uint32_t length = 0;
};

// How far the clear bits from start on go, at most wanted
std::uint32_t clear_from(const std::span<const std::byte> bits, const std::uint32_t start, const std::uint32_t count,
	const std::uint32_t wanted)
{
	std::uint32_t length = 0;
	while (length < wanted && start + length < count && !has_bit(bits, start + length)) {
		++length;
	}
	return length;
}

// The first wanted clear bits in a row, or the longest there are
FreeRun find_run(const std::span<const std::byte> bits, const std::uint32_t count, const std::uint32_t wanted)
{
	FreeRun best;
	for (std::uint32_t bit = 0; bit < count;) {
		if (bit % 8 == 0 && bits[bit / 8] == std::byte{0xFF}) {
			bit += 8;
			continue;
		}
		const auto length = clear_from(bits, bit, count, wanted);
		if (length > best.length) {
			best = FreeRun{bit, length};
			if (length == wanted) {
				break;
			}
		}
		bit += length + 1;
	}
	return best;
}

bool is_power_of(std::uint32_t number, const std::uint32_t base)
{
	while (number % base == 0) {
		number /= base;
	}
	return number == 1;
}

} // namespace fs::ext4::detail

namespace fs::ext4 {

Change::Group *Change::group_of(const std::uint32_t number)
{
	if (const auto known = groups_.find(number); known != groups_.end()) {
		return &known->second;
	}
	GroupDescriptor descriptor;
	if (!group(number, descriptor)) {
		return nullptr;
	}
	auto &added = groups_[number];
	added.descriptor = descriptor;
	return &added;
}

std::uint32_t Change::blocks_in(const std::uint32_t group) const
{
	const auto first = layout_.first_data_block + std::uint64_t{group} * layout_.blocks_per_group;
	return static_cast<std::uint32_t>(std::min<std::uint64_t>(layout_.blocks_per_group, layout_.blocks - first));
}

bool Change::has_superblock(const std::uint32_t group) const
{
	return !layout_.has_sparse_superblocks || group <= 1 || detail::is_power_of(group, 3) || detail::is_power_of(group, 5)
		|| detail::is_power_of(group, 7);
}

// The bitmap of a group nothing was put in since the volume was made
// (NO_BLOCK_BITMAP): only its own metadata, as far as that is in it
bool Change::make_block_bitmap(const std::uint32_t number, const Group &group, const std::span<std::byte> bitmap) const
{
	std::memset(bitmap.data(), 0, bitmap.size());
	const auto count = blocks_in(number);
	const auto first = layout_.first_data_block + std::uint64_t{number} * layout_.blocks_per_group;
	const auto use = [&](const std::uint64_t start, const std::uint64_t length) {
		for (std::uint64_t block = start; block < start + length; ++block) {
			if (block >= first && block - first < count) {
				detail::set_bit(bitmap, static_cast<std::uint32_t>(block - first));
			}
		}
	};
	if (has_superblock(number)) {
		const auto descriptors = (std::uint64_t{layout_.groups} * layout_.descriptor_size + layout_.block_size - 1) / layout_.block_size;
		use(first, 1 + descriptors + layout_.reserved_descriptor_blocks);
	}
	use(group.descriptor.block_bitmap(), 1);
	use(group.descriptor.inode_bitmap(), 1);
	use(group.descriptor.inode_table(),
		(std::uint64_t{layout_.inodes_per_group} * layout_.inode_size + layout_.block_size - 1) / layout_.block_size);
	for (std::uint32_t bit = count; bit < layout_.block_size * 8; ++bit) {
		detail::set_bit(bitmap, bit);
	}
	return true;
}

bool Change::load_block_bitmap(const std::uint32_t number, Group &group)
{
	if (group.block_bitmap != nullptr) {
		return true;
	}
	auto bitmap = make_block();
	if (bitmap == nullptr) {
		return false;
	}
	const auto bytes = bytes_of(bitmap);
	const auto &descriptor = group.descriptor;
	if (layout_.has_checksums && (descriptor.flags & NO_BLOCK_BITMAP) != 0) {
		if (!make_block_bitmap(number, group, bytes)) {
			return false;
		}
	} else {
		if (!read_metadata(descriptor.block_bitmap(), 0, bytes)) {
			return false;
		}
		auto good = descriptor;
		good.set_block_bitmap_checksum(checksums::of_bitmap(layout_.seed, bytes.first(layout_.blocks_per_group / 8)));
		if (layout_.has_checksums && (good.block_bitmap_checksum_low != descriptor.block_bitmap_checksum_low
			|| (layout_.descriptor_size >= sizeof(GroupDescriptor)
				&& good.block_bitmap_checksum_high != descriptor.block_bitmap_checksum_high))) {
			return false;
		}
	}
	if (detail::clear_bits_in(bytes, blocks_in(number)) != descriptor.free_blocks()) {
		return false;
	}
	group.block_bitmap = std::move(bitmap);
	return true;
}

bool Change::load_inode_bitmap(const std::uint32_t, Group &group)
{
	if (group.inode_bitmap != nullptr) {
		return true;
	}
	auto bitmap = make_block();
	if (bitmap == nullptr) {
		return false;
	}
	const auto bytes = bytes_of(bitmap);
	const auto &descriptor = group.descriptor;
	if (layout_.has_checksums && (descriptor.flags & NO_INODE_BITMAP) != 0) {
		std::memset(bytes.data(), 0, bytes.size());
		for (std::uint32_t bit = layout_.inodes_per_group; bit < layout_.block_size * 8; ++bit) {
			detail::set_bit(bytes, bit);
		}
	} else {
		if (!read_metadata(descriptor.inode_bitmap(), 0, bytes)) {
			return false;
		}
		auto good = descriptor;
		good.set_inode_bitmap_checksum(checksums::of_bitmap(layout_.seed, bytes.first(layout_.inodes_per_group / 8)));
		if (layout_.has_checksums && (good.inode_bitmap_checksum_low != descriptor.inode_bitmap_checksum_low
			|| (layout_.descriptor_size >= sizeof(GroupDescriptor)
				&& good.inode_bitmap_checksum_high != descriptor.inode_bitmap_checksum_high))) {
			return false;
		}
	}
	if (detail::clear_bits_in(bytes, layout_.inodes_per_group) != descriptor.free_inodes()) {
		return false;
	}
	group.inode_bitmap = std::move(bitmap);
	return true;
}

void Change::take(const std::uint32_t, Group &group, const std::uint32_t bit, const std::uint32_t count)
{
	for (std::uint32_t i = 0; i < count; ++i) {
		detail::set_bit(bytes_of(group.block_bitmap), bit + i);
	}
	group.descriptor.set_free_blocks(group.descriptor.free_blocks() - count);
	group.descriptor.flags = static_cast<std::uint16_t>(group.descriptor.flags & ~NO_BLOCK_BITMAP);
	group.is_changed = true;
	group.are_blocks_changed = true;
	free_blocks_ -= count;
}

Result Change::allocate(const std::uint64_t goal, const std::uint32_t wanted, std::uint64_t &start, std::uint32_t &count)
{
	const auto in_range = std::clamp<std::uint64_t>(goal, layout_.first_data_block, layout_.blocks - 1) - layout_.first_data_block;
	const auto first_group = static_cast<std::uint32_t>(in_range / layout_.blocks_per_group);
	const auto goal_bit = static_cast<std::uint32_t>(in_range % layout_.blocks_per_group);
	const auto used = make_block();	// or freed since the last commit
	if (used == nullptr) {
		return Result::FAILED;
	}
	const auto bits = bytes_of(used);
	for (const auto least : {std::min(wanted, detail::GOOD_RUN), 1u}) {
		for (std::uint32_t i = 0; i < layout_.groups; ++i) {
			const auto number = static_cast<std::uint32_t>((std::uint64_t{first_group} + i) % layout_.groups);
			auto *const group = group_of(number);
			if (group == nullptr) {
				return Result::FAILED;
			}
			if (group->descriptor.free_blocks() < (i == 0 ? 1 : least)) {
				continue;
			}
			if (!load_block_bitmap(number, *group)) {
				return Result::FAILED;
			}
			std::memcpy(bits.data(), group->block_bitmap.get(), bits.size());
			for (const auto *const freed : {volume_.has_freed_blocks() ? &volume_.freed_ : nullptr, &freed_}) {
				if (freed == nullptr) {
					continue;
				}
				if (const auto of_group = freed->find(number); of_group != freed->end()) {
					for (std::size_t at = 0; at < bits.size(); ++at) {
						bits[at] |= of_group->second[at];
					}
				}
			}
			const auto blocks = blocks_in(number);
			detail::FreeRun run;
			if (i == 0) {
				run = {goal_bit, detail::clear_from(bits, goal_bit, blocks, wanted)};
			}
			if (run.length == 0) {
				run = detail::find_run(bits, blocks, wanted);
				if (run.length < least) {
					continue;
				}
			}
			take(number, *group, run.start, run.length);
			start = layout_.first_data_block + std::uint64_t{number} * layout_.blocks_per_group + run.start;
			count = run.length;
			return Result::DONE;
		}
	}
	return Result::NO_SPACE;
}

bool Change::free(std::uint64_t start, std::uint32_t count)
{
	if (start < layout_.first_data_block || !are_in_volume(start, count)) {
		return false;
	}
	for (auto block = changed_.lower_bound(start); block != changed_.end() && block->first < start + count;) {
		block = changed_.erase(block);
	}
	while (count != 0) {
		const auto in_range = start - layout_.first_data_block;
		const auto number = static_cast<std::uint32_t>(in_range / layout_.blocks_per_group);
		const auto bit = static_cast<std::uint32_t>(in_range % layout_.blocks_per_group);
		const auto here = std::min(count, blocks_in(number) - bit);
		auto *const group = group_of(number);
		if (group == nullptr || !load_block_bitmap(number, *group)) {
			return false;
		}
		auto &freed = freed_[number];
		if (freed == nullptr) {
			if ((freed = make_block()) == nullptr) {
				return false;
			}
			std::memset(freed.get(), 0, layout_.block_size);
		}
		const auto bitmap = bytes_of(group->block_bitmap);
		for (std::uint32_t i = bit; i < bit + here; ++i) {
			if (!detail::has_bit(bitmap, i)) {
				return false;	// it was free: the volume is damaged
			}
			detail::clear_bit(bitmap, i);
			detail::set_bit(bytes_of(freed), i);
		}
		group->descriptor.set_free_blocks(group->descriptor.free_blocks() + here);
		group->is_changed = true;
		group->are_blocks_changed = true;
		free_blocks_ += here;
		start += here;
		count -= here;
	}
	return true;
}

Result Change::allocate_inode(const std::uint32_t near, const bool is_directory, std::uint32_t &inode)
{
	const auto first_group = (near - 1) / layout_.inodes_per_group;
	for (std::uint32_t i = 0; i < layout_.groups; ++i) {
		const auto number = static_cast<std::uint32_t>((std::uint64_t{first_group} + i) % layout_.groups);
		auto *const group = group_of(number);
		if (group == nullptr) {
			return Result::FAILED;
		}
		if (group->descriptor.free_inodes() == 0) {
			continue;
		}
		// (the blocks' too: Linux doesn't expect used inodes in a group without that bitmap)
		if (!load_inode_bitmap(number, *group) || !load_block_bitmap(number, *group)) {
			return Result::FAILED;
		}
		const auto bitmap = bytes_of(group->inode_bitmap);
		std::uint32_t bit = number == 0 ? layout_.first_inode - 1 : 0;
		while (bit < layout_.inodes_per_group && detail::has_bit(bitmap, bit)) {
			++bit;
		}
		if (bit >= layout_.inodes_per_group) {
			continue;
		}
		detail::set_bit(bitmap, bit);
		auto &descriptor = group->descriptor;
		descriptor.set_free_inodes(descriptor.free_inodes() - 1);
		if (is_directory) {
			descriptor.set_directories(descriptor.directories() + 1);
		}
		if (layout_.has_checksums) {
			const auto unused = (descriptor.flags & NO_INODE_BITMAP) != 0 ? layout_.inodes_per_group : descriptor.unused_inodes();
			descriptor.set_unused_inodes(std::min(unused, layout_.inodes_per_group - bit - 1));
			group->are_blocks_changed = group->are_blocks_changed || (descriptor.flags & NO_BLOCK_BITMAP) != 0;
			descriptor.flags = static_cast<std::uint16_t>(descriptor.flags & ~(NO_INODE_BITMAP | NO_BLOCK_BITMAP));
		}
		group->is_changed = true;
		group->are_inodes_changed = true;
		--free_inodes_;
		inode = number * layout_.inodes_per_group + bit + 1;
		return Result::DONE;
	}
	return Result::NO_SPACE;
}

bool Change::free_inode(const std::uint32_t inode, const bool is_directory)
{
	const auto number = (inode - 1) / layout_.inodes_per_group;
	const auto bit = (inode - 1) % layout_.inodes_per_group;
	auto *const group = group_of(number);
	if (group == nullptr || inode < layout_.first_inode || !load_inode_bitmap(number, *group)
		|| !detail::has_bit(bytes_of(group->inode_bitmap), bit) || (is_directory && group->descriptor.directories() == 0)) {
		return false;
	}
	detail::clear_bit(bytes_of(group->inode_bitmap), bit);
	auto &descriptor = group->descriptor;
	descriptor.set_free_inodes(descriptor.free_inodes() + 1);
	if (is_directory) {
		descriptor.set_directories(descriptor.directories() - 1);
	}
	group->is_changed = true;
	group->are_inodes_changed = true;
	++free_inodes_;
	return true;
}

bool Change::store_groups()
{
	for (auto &[number, group] : groups_) {
		if (!group.is_changed) {
			continue;
		}
		auto &descriptor = group.descriptor;
		if (group.are_blocks_changed) {
			descriptor.set_block_bitmap_checksum(layout_.has_checksums
				? checksums::of_bitmap(layout_.seed, bytes_of(group.block_bitmap).first(layout_.blocks_per_group / 8)) : 0);
			changed_[descriptor.block_bitmap()] = std::move(group.block_bitmap);
		}
		if (group.are_inodes_changed) {
			descriptor.set_inode_bitmap_checksum(layout_.has_checksums
				? checksums::of_bitmap(layout_.seed, bytes_of(group.inode_bitmap).first(layout_.inodes_per_group / 8)) : 0);
			changed_[descriptor.inode_bitmap()] = std::move(group.inode_bitmap);
		}
		const auto block = edit(layout_.descriptor_block(number));
		if (block.empty()) {
			return false;
		}
		const auto record = block.subspan(layout_.descriptor_offset(number), layout_.descriptor_size);
		put_record(record, descriptor);
		if (layout_.has_checksums) {
			checksums::seal_group(layout_.seed, number, record);
		}
	}
	return true;
}

} // namespace fs::ext4
