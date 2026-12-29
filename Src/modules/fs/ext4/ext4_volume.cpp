// An ext4 volume, read only (ext4_volume.h)
#include "ext4/ext4_volume.h"

#include "ext4/ext4_checksums.h"
#include "ext4/ext4_structures.h"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <span>
#include <string>
#include <string_view>

namespace fs::ext4::detail {

constexpr std::uint32_t KNOWN_FEATURES = incompatible::FILE_TYPE | incompatible::RECOVER | incompatible::EXTENTS
	| incompatible::WIDE | incompatible::FLEXIBLE_GROUPS | incompatible::CHECKSUM_SEED;

constexpr std::uint32_t MOST_LOG_BLOCK_SIZE = 6;	// 64KB, the format's largest
constexpr std::uint32_t MOST_DEPTH = 5;			// of an extent tree
constexpr std::uint32_t DESCRIPTOR_SIZE = 32;		// without WIDE
constexpr std::uint32_t SECTOR_SIZE = 512;		// the only one read_cached has room for

std::uint64_t wide(const std::uint32_t high, const std::uint32_t low)
{
	return std::uint64_t{high} << 32 | low;
}

// A block of 64KB doesn't fit record_length's 16 bits
std::uint32_t length_of(const DirectoryRecord &record, const std::uint32_t block_size)
{
	const std::uint32_t length = record.record_length;
	return block_size > 0xFFFF && (length == 0xFFFF || length == 0) ? block_size : length;
}

// The last of a node's entries that starts at or before file_block, and
// where the one after it starts (next stays if there is none); false if
// the first starts later
template <typename Entry>
bool entry_for(const std::span<const std::byte> node, const std::uint32_t count, const std::uint32_t file_block, Entry &entry,
	std::uint64_t &next)
{
	bool is_found = false;
	for (std::uint32_t i = 0; i < count; ++i) {
		const auto candidate = record_of<Entry>(node.subspan(sizeof(ExtentHeader) + i * sizeof(Entry)));
		if (candidate.file_block > file_block) {
			next = std::min<std::uint64_t>(next, candidate.file_block);
			break;
		}
		entry = candidate;
		is_found = true;
	}
	return is_found;
}

} // namespace fs::ext4::detail

namespace fs::ext4 {

std::uint32_t Node::modified() const
{
	constexpr std::size_t EXTRA_END = offsetof(Inode, modified_extra) + sizeof(inode.modified_extra);
	std::int64_t seconds = static_cast<std::int32_t>(inode.modified);
	if (inode.has_up_to(EXTRA_END)) {
		seconds += std::int64_t{inode.modified_extra & 3} << 32;
	}
	return static_cast<std::uint32_t>(std::clamp<std::int64_t>(seconds, 0, std::numeric_limits<std::uint32_t>::max()));
}

Refusal Volume::open(qos::storage::BlockDevice &device, const std::uint32_t first_sector, const std::uint32_t sectors)
{
	const std::uint32_t sector_size = device.block_size();
	if (sector_size != detail::SECTOR_SIZE) {
		return Refusal::NOT_SUPPORTED;
	}
	const std::uint32_t superblock_sectors = sizeof(Superblock) / sector_size;
	const std::uint32_t superblock_at = SUPERBLOCK_OFFSET / sector_size;
	if (sectors < superblock_at + superblock_sectors) {
		return Refusal::NO_SUPERBLOCK;
	}
	std::byte record[sizeof(Superblock)];
	if (!device.read(first_sector + superblock_at, superblock_sectors, record)) {
		return Refusal::NO_SUPERBLOCK;
	}
	const auto superblock = record_of<Superblock>(record);
	if (superblock.magic != SUPERBLOCK_MAGIC) {
		return Refusal::NO_SUPERBLOCK;
	}
	if (superblock.revision == 0 || (superblock.incompatible & ~detail::KNOWN_FEATURES) != 0
		|| (superblock.incompatible & incompatible::EXTENTS) == 0 || (superblock.incompatible & incompatible::FILE_TYPE) == 0) {
		return Refusal::NOT_SUPPORTED;
	}
	has_checksums_ = (superblock.read_only_compatible & read_only_compatible::METADATA_CHECKSUMS) != 0;
	if (has_checksums_ && checksums::of_superblock(record) != superblock.checksum) {
		return Refusal::DAMAGED;
	}
	device_ = &device;
	first_sector_ = first_sector;
	if (const auto refusal = take_layout(superblock, sectors); refusal != Refusal::NONE) {
		return refusal;
	}
	if ((superblock.incompatible & incompatible::RECOVER) != 0) {
		return Refusal::NEEDS_RECOVERY;
	}
	Node root;
	return node(ROOT_INODE, root) && root.is_directory() ? Refusal::NONE : Refusal::DAMAGED;
}

Refusal Volume::take_layout(const Superblock &superblock, const std::uint32_t sectors)
{
	const bool is_wide = (superblock.incompatible & incompatible::WIDE) != 0;
	if (superblock.log_block_size > detail::MOST_LOG_BLOCK_SIZE) {
		return Refusal::DAMAGED;
	}
	block_size_ = 1024u << superblock.log_block_size;
	blocks_ = detail::wide(is_wide ? superblock.blocks_high : 0, superblock.blocks_low);
	free_blocks_ = detail::wide(is_wide ? superblock.free_blocks_high : 0, superblock.free_blocks_low);
	first_data_block_ = superblock.first_data_block;
	blocks_per_group_ = superblock.blocks_per_group;
	inodes_ = superblock.inodes;
	inodes_per_group_ = superblock.inodes_per_group;
	inode_size_ = superblock.inode_size;
	descriptor_size_ = is_wide ? superblock.descriptor_size : detail::DESCRIPTOR_SIZE;
	seed_ = checksums::volume_seed(superblock);
	std::copy(std::begin(superblock.label), std::end(superblock.label), label_);
	if (block_size_ % device_->block_size() != 0 || first_data_block_ >= blocks_ || free_blocks_ > blocks_
		|| blocks_per_group_ == 0 || inodes_per_group_ == 0 || inodes_ < ROOT_INODE
		|| inode_size_ < INODE_BASE || inode_size_ > block_size_ || !std::has_single_bit(inode_size_)
		|| descriptor_size_ < (is_wide ? sizeof(GroupDescriptor) : detail::DESCRIPTOR_SIZE) || descriptor_size_ > block_size_
		|| !std::has_single_bit(descriptor_size_)) {
		return Refusal::DAMAGED;
	}
	const auto groups = (blocks_ - first_data_block_ + blocks_per_group_ - 1) / blocks_per_group_;
	if ((inodes_ - 1) / inodes_per_group_ >= groups) {
		return Refusal::DAMAGED;
	}
	return blocks_ > sectors / (block_size_ / device_->block_size()) ? Refusal::PAST_THE_END : Refusal::NONE;
}

std::string_view Volume::label() const
{
	return {label_, static_cast<std::size_t>(std::find(std::begin(label_), std::end(label_), '\0') - label_)};
}

Volume::Block Volume::make_block() const
{
	return Block{new (std::nothrow) std::byte[block_size_]};
}

bool Volume::are_in_volume(const std::uint64_t first, const std::uint32_t count) const
{
	return first < blocks_ && count <= blocks_ - first;
}

// (take_layout: all of the volume's blocks lie in 32-bit sector numbers)
bool Volume::read_blocks(const std::uint64_t first, const std::uint32_t count, const std::span<std::byte> out)
{
	const std::uint32_t sectors_per_block = block_size_ / device_->block_size();
	return are_in_volume(first, count) && device_->read(first_sector_ + static_cast<std::uint32_t>(first) * sectors_per_block,
		count * sectors_per_block, out.data());
}

bool Volume::read_cached(const std::uint64_t block, const std::uint32_t offset, const std::span<std::byte> out)
{
	if (!are_in_volume(block, 1)) {
		return false;
	}
	const std::uint32_t sector_size = device_->block_size();
	const std::uint32_t block_sector = first_sector_ + static_cast<std::uint32_t>(block) * (block_size_ / sector_size);
	std::byte sector[detail::SECTOR_SIZE];
	for (std::size_t done = 0; done < out.size();) {
		const auto at = offset + static_cast<std::uint32_t>(done);
		const std::uint32_t in_sector = at % sector_size;
		const std::size_t size = std::min<std::size_t>(sector_size - in_sector, out.size() - done);
		const bool is_whole = size == sector_size;
		if (!device_->read(block_sector + at / sector_size, 1, is_whole ? out.data() + done : sector)) {
			return false;
		}
		if (!is_whole) {
			std::memcpy(out.data() + done, sector + in_sector, size);
		}
		done += size;
	}
	return true;
}

bool Volume::node(const std::uint32_t number, Node &node)
{
	const auto buffer = make_block();	// (room for either record)
	if (buffer == nullptr || number == 0 || number > inodes_) {
		return false;
	}
	const std::uint32_t group = (number - 1) / inodes_per_group_;
	const std::uint64_t descriptor_at = std::uint64_t{group} * descriptor_size_;
	const auto descriptor_record = bytes_of(buffer).first(descriptor_size_);
	if (!read_cached(first_data_block_ + 1 + descriptor_at / block_size_, static_cast<std::uint32_t>(descriptor_at % block_size_),
		    descriptor_record)) {
		return false;
	}
	const auto descriptor = record_of<GroupDescriptor>(descriptor_record);
	if (has_checksums_ && checksums::of_group(seed_, group, descriptor_record) != descriptor.checksum) {
		return false;
	}
	const std::uint64_t inode_at = std::uint64_t{(number - 1) % inodes_per_group_} * inode_size_;
	const auto table = detail::wide(descriptor.inode_table_high, descriptor.inode_table_low);
	const auto record = bytes_of(buffer).first(inode_size_);
	if (table == 0 || table >= blocks_
		|| !read_cached(table + inode_at / block_size_, static_cast<std::uint32_t>(inode_at % block_size_), record)) {
		return false;
	}
	const auto inode = record_of<Inode>(record);
	if (inode.links == 0 || inode.mode == 0 || (inode_size_ > INODE_BASE && inode.extra_size > inode_size_ - INODE_BASE)
		|| (has_checksums_ && !checksums::is_good_inode(seed_, number, record))) {
		return false;
	}
	node.number = number;
	node.inode = inode;
	return true;
}

bool Volume::run_at(const Node &node, const std::uint32_t file_block, Run &run)
{
	if ((node.inode.flags & HAS_EXTENTS) == 0) {
		return false;	// ext2's and ext3's block maps
	}
	const auto seed = checksums::inode_seed(seed_, node.number, node.inode.generation);
	Block block;
	std::span<const std::byte> bytes = std::as_bytes(std::span{node.inode.content});
	std::uint64_t next = std::uint64_t{1} << 32;	// where the first entry past file_block starts
	auto header = record_of<ExtentHeader>(bytes);
	if (header.depth > detail::MOST_DEPTH) {
		return false;
	}
	for (;;) {
		if (header.magic != EXTENT_MAGIC || header.count > header.capacity
			|| sizeof(ExtentHeader) + std::size_t{header.capacity} * sizeof(Extent) > bytes.size()) {
			return false;
		}
		if (header.depth == 0) {
			break;
		}
		ExtentIndex index;
		if (!detail::entry_for(bytes, header.count, file_block, index, next)) {
			run = Run{0, static_cast<std::uint32_t>(std::min<std::uint64_t>(next - file_block, 0xFFFFFFFF)), true};
			return true;
		}
		if (block == nullptr && (block = make_block()) == nullptr) {
			return false;
		}
		const std::uint32_t depth = header.depth;
		if (!read_cached(detail::wide(index.child_high, index.child_low), 0, bytes_of(block))) {
			return false;
		}
		bytes = bytes_of(block);
		header = record_of<ExtentHeader>(bytes);
		if (header.depth != depth - 1 || (has_checksums_ && !checksums::is_good_extent_block(seed, bytes))) {
			return false;
		}
	}
	Extent extent;
	if (detail::entry_for(bytes, header.count, file_block, extent, next)) {
		const bool is_reserved = extent.length > MOST_BLOCKS_WRITTEN;
		const std::uint32_t length = is_reserved ? extent.length - MOST_BLOCKS_WRITTEN : extent.length;
		const std::uint32_t into = file_block - extent.file_block;
		if (into < length) {
			run = Run{detail::wide(extent.start_high, extent.start_low) + into, length - into, is_reserved};
			return true;
		}
	}
	run = Run{0, static_cast<std::uint32_t>(std::min<std::uint64_t>(next - file_block, 0xFFFFFFFF)), true};
	return true;
}

bool Volume::read_content(const Node &node, const std::uint64_t offset, const std::span<std::byte> out,
	const bool is_cached)
{
	std::size_t done = 0;
	while (done < out.size()) {
		const std::uint64_t at = offset + done;
		const std::uint64_t file_block = at / block_size_;
		const auto in_block = static_cast<std::uint32_t>(at % block_size_);
		const std::size_t left = out.size() - done;
		Run run;
		if (file_block > 0xFFFFFFFF || !run_at(node, static_cast<std::uint32_t>(file_block), run)) {
			return false;
		}
		if (run.is_zeros) {
			const auto size = static_cast<std::size_t>(std::min<std::uint64_t>(std::uint64_t{run.length} * block_size_ - in_block, left));
			std::memset(out.data() + done, 0, size);
			done += size;
		} else if (!is_cached && in_block == 0 && left >= block_size_) {
			const auto blocks = static_cast<std::uint32_t>(std::min<std::size_t>(run.length, left / block_size_));
			const std::size_t size = std::size_t{blocks} * block_size_;
			if (!read_blocks(run.start, blocks, out.subspan(done, size))) {
				return false;
			}
			done += size;
		} else {
			const std::size_t size = std::min<std::size_t>(block_size_ - in_block, left);
			if (!read_cached(run.start, in_block, out.subspan(done, size))) {
				return false;
			}
			done += size;
		}
	}
	return true;
}

bool Volume::read(const Node &node, const std::uint64_t offset, const std::span<char> out, std::uint32_t &done)
{
	done = 0;
	if (node.inode.kind() != FileKind::REGULAR) {
		return false;
	}
	const auto size = node.inode.size();
	if (offset >= size) {
		return true;
	}
	const auto wanted = static_cast<std::uint32_t>(std::min<std::uint64_t>(size - offset, out.size()));
	if (!read_content(node, offset, std::as_writable_bytes(out.first(wanted)), false)) {
		return false;
	}
	done = wanted;
	return true;
}

bool Volume::target(const Node &link, std::string &target)
{
	const auto size = link.inode.size();
	if (link.inode.kind() != FileKind::LINK || size >= block_size_) {
		return false;
	}
	if (size < CONTENT_SIZE) {
		target.assign(reinterpret_cast<const char *>(link.inode.content), static_cast<std::size_t>(size));
		return true;
	}
	target.resize(static_cast<std::size_t>(size));
	return read_content(link, 0, std::as_writable_bytes(std::span{target}), true);
}

template <typename Take>
bool Volume::find_entry(const Node &directory, const std::uint64_t offset, Take take)
{
	const auto block = make_block();
	const auto size = directory.inode.size();
	if (block == nullptr || !directory.is_directory() || size % block_size_ != 0) {
		return false;
	}
	const auto bytes = bytes_of(block);
	const auto seed = checksums::inode_seed(seed_, directory.number, directory.inode.generation);
	const bool is_hashed = (directory.inode.flags & HASHED_DIRECTORY) != 0;
	auto in_block = static_cast<std::uint32_t>(offset % block_size_);
	for (std::uint64_t start = offset - in_block; start < size; start += block_size_) {
		if (!read_content(directory, start, bytes, true)
			|| (has_checksums_ && !checksums::is_good_directory_block(seed, bytes, is_hashed, start == 0))) {
			return false;
		}
		// a hash index's blocks look like unused entries here
		for (std::uint32_t at = in_block; at < block_size_;) {
			if (block_size_ - at < sizeof(DirectoryRecord)) {
				return false;
			}
			const auto record = record_of<DirectoryRecord>(bytes.subspan(at));
			const auto length = detail::length_of(record, block_size_);
			if (length < sizeof(DirectoryRecord) + record.name_length || length % 4 != 0 || length > block_size_ - at) {
				return false;
			}
			const std::string_view name{reinterpret_cast<const char *>(bytes.data()) + at + sizeof(DirectoryRecord), record.name_length};
			if (record.inode != 0 && take(record.inode, name, start + at)) {
				return true;
			}
			at += length;
		}
		in_block = 0;
	}
	return false;
}

bool Volume::lookup(std::string_view path, Node &found)
{
	if (!node(ROOT_INODE, found)) {
		return false;
	}
	while (!path.empty()) {
		const auto slash = std::min(path.find('/'), path.size());
		const auto part = path.substr(0, slash);
		path.remove_prefix(std::min(slash + 1, path.size()));
		if (part.empty()) {
			continue;
		}
		std::uint32_t number = 0;
		const auto is_part = [&](const std::uint32_t inode, const std::string_view name, std::uint64_t) {
			number = inode;
			return name == part;
		};
		if (!find_entry(found, 0, is_part) || !node(number, found)) {
			return false;
		}
	}
	return true;
}

bool Volume::entry(const Node &directory, const std::uint32_t index, Position &from, Node &found, std::string &name)
{
	if (from.directory != directory.number || from.index > index || from.offset > directory.inode.size()) {
		from = Position{directory.number, 0, 0};
	}
	std::uint32_t number = 0;
	auto passed = from.index;
	const auto is_wanted = [&](const std::uint32_t inode, const std::string_view entry_name, const std::uint64_t at) {
		if (entry_name == "." || entry_name == "..") {
			return false;
		}
		if (passed++ != index) {
			return false;
		}
		from = Position{directory.number, index, at};
		number = inode;
		name = entry_name;
		return true;
	};
	if (!find_entry(directory, from.offset, is_wanted)) {
		return false;
	}
	if (!node(number, found)) {
		found = Node{number, {}};
	}
	return true;
}

} // namespace fs::ext4
