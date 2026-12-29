// The blocks of an ext4 file or directory changed: its extents, and what is
// in them (ext4_change.h). The whole extent tree is read, changed as a list
// and stored again, packed; only blocks of it that differ then count as
// changed.
#include "ext4/ext4_change.h"

#include "ext4/ext4_checksums.h"
#include "ext4/ext4_reader.h"
#include "ext4/ext4_structures.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <utility>
#include <vector>

namespace fs::ext4::detail {

constexpr std::uint32_t MOST_DEPTH = 5;
constexpr std::uint32_t ROOT_ENTRIES = (CONTENT_SIZE - sizeof(ExtentHeader)) / sizeof(Extent);
static_assert(ROOT_ENTRIES == 4);

Extent extent_of(const std::uint32_t file_block, const std::uint64_t start, const std::uint32_t count, const bool is_reserved)
{
	return Extent{file_block, static_cast<std::uint16_t>(is_reserved ? count + MOST_BLOCKS_WRITTEN : count),
		static_cast<std::uint16_t>(start >> 32), static_cast<std::uint32_t>(start)};
}

// Whether next goes on where extent ends, in the file and on the volume
bool is_continued(const Extent &extent, const Extent &next)
{
	const auto count = extent.block_count() + next.block_count();
	return extent.is_reserved() == next.is_reserved() && extent.end() == next.file_block
		&& extent.start() + extent.block_count() == next.start()
		&& count <= (extent.is_reserved() ? MOST_BLOCKS_WRITTEN - 1 : MOST_BLOCKS_WRITTEN);
}

void join(std::vector<Extent> &extents)
{
	std::size_t kept = 0;
	for (std::size_t i = 1; i < extents.size(); ++i) {
		auto &last = extents[kept];
		if (is_continued(last, extents[i])) {
			last = extent_of(last.file_block, last.start(), last.block_count() + extents[i].block_count(), last.is_reserved());
		} else {
			extents[++kept] = extents[i];
		}
	}
	if (!extents.empty()) {
		extents.resize(kept + 1);
	}
}

// A node of the tree: a header and entries (Extent or ExtentIndex)
template <typename Entry>
void put_node(const std::span<std::byte> node, const std::uint32_t capacity, const std::uint32_t depth, const std::span<const Entry> entries)
{
	std::memset(node.data(), 0, node.size());
	put_record(node, ExtentHeader{EXTENT_MAGIC, static_cast<std::uint16_t>(entries.size()), static_cast<std::uint16_t>(capacity),
		static_cast<std::uint16_t>(depth), 0});
	std::ranges::copy(std::as_bytes(entries), node.begin() + sizeof(ExtentHeader));
}

} // namespace fs::ext4::detail

namespace fs::ext4 {

bool Change::load_tree_node(const Node &node, const std::uint64_t number, const std::uint32_t depth, Tree &tree)
{
	const auto block = make_block();
	if (block == nullptr || !are_in_volume(number, 1) || !read_metadata(number, 0, bytes_of(block))) {
		return false;
	}
	const auto bytes = bytes_of(block);
	const auto header = record_of<ExtentHeader>(bytes);
	if (header.magic != EXTENT_MAGIC || header.depth != depth || header.count > header.capacity
		|| sizeof(ExtentHeader) + std::size_t{header.capacity} * sizeof(Extent) > bytes.size()
		|| (layout_.has_checksums && !checksums::is_good_extent_block(seed_of(node), bytes))) {
		return false;
	}
	(depth == 0 ? tree.leaves : tree.indexes).push_back(number);
	const auto before = tree.extents.size();
	for (std::uint32_t i = 0; i < header.count; ++i) {
		const auto entry = bytes.subspan(sizeof(ExtentHeader) + i * sizeof(Extent));
		if (depth == 0) {
			tree.extents.push_back(record_of<Extent>(entry));
			continue;
		}
		const auto index = record_of<ExtentIndex>(entry);
		if (!load_tree_node(node, wide(index.child_high, index.child_low), depth - 1, tree)) {
			return false;
		}
	}
	// in order all the time, so also a tree that is damaged comes to an end
	const auto &extents = tree.extents;
	return std::is_sorted(extents.begin() + static_cast<std::ptrdiff_t>(before == 0 ? 0 : before - 1), extents.end(),
		[](const Extent &a, const Extent &b) { return a.file_block < b.file_block; });
}

bool Change::load_tree(const Node &node, Tree &tree)
{
	const std::span<const std::byte> root = std::as_bytes(std::span{node.inode.content});
	const auto header = record_of<ExtentHeader>(root);
	if ((node.inode.flags & HAS_EXTENTS) == 0 || header.magic != EXTENT_MAGIC || header.count > header.capacity
		|| header.capacity > detail::ROOT_ENTRIES || header.depth > detail::MOST_DEPTH) {
		return false;
	}
	for (std::uint32_t i = 0; i < header.count; ++i) {
		const auto entry = root.subspan(sizeof(ExtentHeader) + i * sizeof(Extent));
		if (header.depth == 0) {
			tree.extents.push_back(record_of<Extent>(entry));
			continue;
		}
		const auto index = record_of<ExtentIndex>(entry);
		if (!load_tree_node(node, wide(index.child_high, index.child_low), header.depth - 1u, tree)) {
			return false;
		}
	}
	std::uint64_t end = 0;
	for (const auto &extent : tree.extents) {
		if (extent.block_count() == 0 || extent.file_block < end || !are_in_volume(extent.start(), extent.block_count())) {
			return false;
		}
		end = extent.end();
	}
	return true;
}

Result Change::store_tree(Node &node, Tree &tree)
{
	const auto capacity = static_cast<std::uint32_t>((layout_.block_size - sizeof(ExtentHeader)) / sizeof(Extent));
	const auto seed = seed_of(node);
	const auto built = make_block();
	const auto there = make_block();
	if (built == nullptr || there == nullptr) {
		return Result::FAILED;
	}
	// The blocks the tree has are used again, in the same order
	std::size_t used_leaves = 0;
	std::size_t used_indexes = 0;
	const auto take_block = [&](std::vector<std::uint64_t> &old, std::size_t &used, std::uint64_t &block, bool &is_old) {
		is_old = used < old.size();
		if (is_old) {
			block = old[used++];
			return Result::DONE;
		}
		std::uint32_t count = 0;
		const auto result = allocate(goal_for(node, tree, 0, 0), 1, block, count);
		if (result == Result::DONE) {
			add_blocks(node, 1);
		}
		return result;
	};
	const auto put_block = [&](const std::uint64_t block, const bool is_old) {
		const auto bytes = bytes_of(built);
		if (layout_.has_checksums) {
			checksums::seal_extent_block(seed, bytes);
		}
		if (is_old && (!read_metadata(block, 0, bytes_of(there)) || std::memcmp(built.get(), there.get(), bytes.size()) == 0)) {
			return true;
		}
		const auto changed = fresh(block);
		if (changed.empty()) {
			return false;
		}
		std::memcpy(changed.data(), built.get(), bytes.size());
		return true;
	};

	detail::join(tree.extents);
	const std::span root = std::as_writable_bytes(std::span{node.inode.content});
	const std::span<const Extent> extents{tree.extents};
	std::vector<ExtentIndex> level;	// what the level above gets
	std::uint32_t depth = 0;
	const auto store_level = [&]<typename Entry>(const std::span<const Entry> entries, std::vector<std::uint64_t> &old, std::size_t &used,
		std::vector<ExtentIndex> &above) {
		for (std::size_t at = 0; at < entries.size(); at += capacity) {
			const auto part = entries.subspan(at, std::min<std::size_t>(capacity, entries.size() - at));
			std::uint64_t block = 0;
			bool is_old = false;
			if (const auto result = take_block(old, used, block, is_old); result != Result::DONE) {
				return result;
			}
			detail::put_node(bytes_of(built), capacity, depth, part);
			if (!put_block(block, is_old)) {
				return Result::FAILED;
			}
			above.push_back(ExtentIndex{part.front().file_block, static_cast<std::uint32_t>(block),
				static_cast<std::uint16_t>(block >> 32), 0});
		}
		++depth;
		return Result::DONE;
	};
	if (extents.size() <= detail::ROOT_ENTRIES) {
		detail::put_node(root, detail::ROOT_ENTRIES, 0, extents);
	} else {
		if (const auto result = store_level(extents, tree.leaves, used_leaves, level); result != Result::DONE) {
			return result;
		}
		while (level.size() > detail::ROOT_ENTRIES) {
			std::vector<ExtentIndex> above;
			if (const auto result = store_level(std::span<const ExtentIndex>{level}, tree.indexes, used_indexes, above);
				result != Result::DONE) {
				return result;
			}
			level = std::move(above);
		}
		detail::put_node(root, detail::ROOT_ENTRIES, depth, std::span<const ExtentIndex>{level});
	}
	const auto free_rest = [&](const std::vector<std::uint64_t> &old, const std::size_t used) {
		for (auto at = used; at < old.size(); ++at) {
			if (!free(old[at], 1)) {
				return false;
			}
			add_blocks(node, -1);
		}
		return true;
	};
	return free_rest(tree.leaves, used_leaves) && free_rest(tree.indexes, used_indexes) ? Result::DONE : Result::FAILED;
}

// After the blocks before file_block (next: the first extent past it), else
// in the inode's group
std::uint64_t Change::goal_for(const Node &node, const Tree &tree, const std::size_t next, const std::uint32_t file_block) const
{
	if (next != 0) {
		const auto &before = tree.extents[next - 1];
		return before.start() + (file_block - before.file_block);
	}
	return layout_.first_data_block + std::uint64_t{(node.number - 1) / layout_.inodes_per_group} * layout_.blocks_per_group;
}

Result Change::take_piece(Node &node, Tree &tree, const std::uint32_t file_block, const std::uint32_t count, Piece &piece)
{
	auto &extents = tree.extents;
	const auto next = std::upper_bound(extents.begin(), extents.end(), file_block,
		[](const std::uint32_t block, const Extent &extent) { return block < extent.file_block; });
	const auto at = static_cast<std::size_t>(next - extents.begin());
	if (at != 0 && extents[at - 1].end() > file_block) {
		const auto extent = extents[at - 1];
		const auto into = file_block - extent.file_block;
		const auto here = std::min(count, extent.block_count() - into);
		piece = Piece{file_block, here, extent.start() + into, extent.is_reserved()};
		if (!extent.is_reserved()) {
			return Result::DONE;
		}
		// the reserved blocks written now apart from those before and after
		std::vector<Extent> parts;
		if (into != 0) {
			parts.push_back(detail::extent_of(extent.file_block, extent.start(), into, true));
		}
		parts.push_back(detail::extent_of(file_block, piece.start, here, false));
		if (const auto left = extent.block_count() - into - here; left != 0) {
			parts.push_back(detail::extent_of(file_block + here, piece.start + here, left, true));
		}
		const auto place = extents.erase(extents.begin() + static_cast<std::ptrdiff_t>(at - 1));
		extents.insert(place, parts.begin(), parts.end());
		return Result::DONE;
	}
	auto wanted = std::min(count, MOST_BLOCKS_WRITTEN);
	if (next != extents.end()) {
		wanted = std::min(wanted, next->file_block - file_block);
	}
	std::uint64_t start = 0;
	std::uint32_t got = 0;
	if (const auto result = allocate(goal_for(node, tree, at, file_block), wanted, start, got); result != Result::DONE) {
		return result;
	}
	add_blocks(node, got);
	const auto added = detail::extent_of(file_block, start, got, false);
	if (at != 0 && detail::is_continued(extents[at - 1], added)) {
		auto &before = extents[at - 1];
		before = detail::extent_of(before.file_block, before.start(), before.block_count() + got, false);
	} else {
		extents.insert(extents.begin() + static_cast<std::ptrdiff_t>(at), added);
	}
	piece = Piece{file_block, got, start, true};
	return Result::DONE;
}

bool Change::cut_tree(Node &node, Tree &tree, const std::uint64_t blocks)
{
	while (!tree.extents.empty() && tree.extents.back().end() > blocks) {
		const auto last = tree.extents.back();
		const auto kept = last.file_block < blocks ? static_cast<std::uint32_t>(blocks - last.file_block) : 0;
		const auto cut = last.block_count() - kept;
		if (!free(last.start() + kept, cut)) {
			return false;
		}
		add_blocks(node, -std::int64_t{cut});
		tree.extents.pop_back();
		if (kept != 0) {
			tree.extents.push_back(detail::extent_of(last.file_block, last.start(), kept, last.is_reserved()));
		}
	}
	return true;
}

bool Change::write_piece(const Piece &piece, const std::uint64_t offset, const std::span<const std::byte> data)
{
	const std::uint32_t size = layout_.block_size;
	const auto end = std::min(offset + data.size(), (std::uint64_t{piece.file_block} + piece.count) * size);
	auto at = std::max(offset, std::uint64_t{piece.file_block} * size);
	const auto block_of = [&](const std::uint64_t position) { return piece.start + (position / size - piece.file_block); };
	while (at < end) {
		const auto in_block = static_cast<std::uint32_t>(at % size);
		const auto from = static_cast<std::size_t>(at - offset);
		if (in_block == 0 && end - at >= size) {
			const auto whole = static_cast<std::size_t>((end - at) / size * size);
			if (!volume_.blocks_.write(block_of(at), data.subspan(from, whole))) {
				return false;
			}
			at += whole;
			continue;
		}
		const auto part = data.subspan(from, static_cast<std::size_t>(std::min<std::uint64_t>(size - in_block, end - at)));
		if (piece.is_new) {
			const auto block = make_block();
			if (block == nullptr) {
				return false;
			}
			std::memset(block.get(), 0, size);
			std::memcpy(block.get() + in_block, part.data(), part.size());
			if (!volume_.blocks_.write(block_of(at), bytes_of(block))) {
				return false;
			}
		} else if (!volume_.blocks_.write_part(block_of(at), in_block, part)) {
			return false;
		}
		at += part.size();
	}
	return true;
}

Result Change::append_block(Node &directory, std::uint32_t &file_block, std::uint64_t &block)
{
	Tree tree;
	const auto blocks = directory.inode.size() / layout_.block_size;
	if (blocks >= 0xFFFFFFFF || !load_tree(directory, tree)) {
		return Result::FAILED;
	}
	file_block = static_cast<std::uint32_t>(blocks);
	Piece piece{};
	if (const auto result = take_piece(directory, tree, file_block, 1, piece); result != Result::DONE) {
		return result;
	}
	if (const auto result = store_tree(directory, tree); result != Result::DONE) {
		return result;
	}
	block = piece.start;
	directory.inode.set_size(directory.inode.size() + layout_.block_size);
	return Result::DONE;
}

} // namespace fs::ext4
