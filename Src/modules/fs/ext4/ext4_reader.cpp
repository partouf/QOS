// Reading an ext4 volume (ext4_reader.h)
#include "ext4/ext4_reader.h"
#include "ext4/ext4_access.h"

#include "ext4/ext4_checksums.h"
#include "ext4/ext4_structures.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <span>
#include <string>
#include <string_view>

namespace fs::ext4::detail {

constexpr std::uint32_t MOST_DEPTH = 5;			// of an extent tree
constexpr std::uint32_t HASH_INFO_LENGTH = 8;

const HashEntry &hash_entry(const std::span<const std::byte> block, const std::uint32_t start, const std::uint32_t position)
{
	return *view_of<HashEntry>(block.subspan(start + std::size_t{position} * HASH_ENTRY_SIZE));
}

// The last of a node's entries that starts at or before file_block, and
// where the one after it starts (next stays if there is none); nullptr if
// the first starts later
template <typename Entry>
const Entry *entry_for(const std::span<const std::byte> node, const std::uint32_t count, const std::uint32_t file_block,
	std::uint64_t &next)
{
	const Entry *found = nullptr;
	for (const auto &entry : views_of<Entry>(node.subspan(sizeof(ExtentHeader)), count)) {
		if (entry.file_block > file_block) {
			next = std::min<std::uint64_t>(next, entry.file_block);
			break;
		}
		found = &entry;
	}
	return found;
}

} // namespace fs::ext4::detail

namespace fs::ext4 {

// A block of 64KB doesn't fit record_length's 16 bits
std::uint32_t length_of(const DirectoryRecord &record, const std::uint32_t block_size)
{
	const std::uint32_t length = record.record_length;
	return block_size > 0xFFFF && (length == 0xFFFF || length == 0) ? block_size : length;
}

std::uint32_t Node::modified() const
{
	constexpr std::size_t EXTRA_END = offsetof(Inode, modified_extra) + sizeof(inode.modified_extra);
	std::int64_t seconds = static_cast<std::int32_t>(inode.modified);
	if (inode.has_up_to(EXTRA_END)) {
		seconds += std::int64_t{inode.modified_extra & 3} << 32;
	}
	return static_cast<std::uint32_t>(std::clamp<std::int64_t>(seconds, 0, std::numeric_limits<std::uint32_t>::max()));
}

Block Reader::make_block() const
{
	return Block{new (std::nothrow) std::byte[layout_.block_size]};
}

bool Reader::are_in_volume(const std::uint64_t first, const std::uint32_t count) const
{
	return first < layout_.blocks && count <= layout_.blocks - first;
}

std::uint32_t Reader::seed_of(const Node &node) const
{
	return checksums::inode_seed(layout_.seed, node.number, node.inode.generation);
}

bool Reader::group(const std::uint32_t number, GroupDescriptor &descriptor)
{
	alignas(GroupDescriptor) std::byte record[MOST_DESCRIPTOR_SIZE];
	const auto bytes = std::span{record}.first(layout_.descriptor_size);
	if (number >= layout_.groups || !read_metadata(layout_.descriptor_block(number), layout_.descriptor_offset(number), bytes)) {
		return false;
	}
	descriptor = record_of<GroupDescriptor>(bytes);
	return !layout_.has_checksums || checksums::of_group(layout_.seed, number, bytes) == descriptor.checksum;
}

bool Reader::place_of(const std::uint32_t number, std::uint64_t &block, std::uint32_t &offset)
{
	GroupDescriptor descriptor;
	if (number == 0 || number > layout_.inodes || !group((number - 1) / layout_.inodes_per_group, descriptor)) {
		return false;
	}
	const std::uint64_t at = std::uint64_t{(number - 1) % layout_.inodes_per_group} * layout_.inode_size;
	const auto table = descriptor.inode_table();
	block = table + at / layout_.block_size;
	offset = static_cast<std::uint32_t>(at % layout_.block_size);
	return table != 0 && table < layout_.blocks && block < layout_.blocks;
}

bool Reader::node(const std::uint32_t number, Node &node)
{
	const auto buffer = make_block();
	std::uint64_t block = 0;
	std::uint32_t offset = 0;
	if (buffer == nullptr || !place_of(number, block, offset)) {
		return false;
	}
	const auto record = bytes_of(buffer).first(layout_.inode_size);
	if (!read_metadata(block, offset, record)) {
		return false;
	}
	const auto inode = record_of<Inode>(record);
	if (inode.links == 0 || inode.mode == 0
		|| (layout_.inode_size > INODE_BASE && inode.extra_size > layout_.inode_size - INODE_BASE)
		|| (layout_.has_checksums && !checksums::is_good_inode(layout_.seed, number, record))) {
		return false;
	}
	node.number = number;
	node.inode = inode;
	return true;
}

bool Reader::run_at(const Node &node, const std::uint32_t file_block, Run &run)
{
	if ((node.inode.flags & HAS_EXTENTS) == 0) {
		return false;	// ext2's and ext3's block maps
	}
	const auto seed = seed_of(node);
	Block block;
	std::span<const std::byte> bytes = std::as_bytes(std::span{node.inode.content});
	std::uint64_t next = std::uint64_t{1} << 32;	// where the first entry past file_block starts
	const auto *header = view_of<ExtentHeader>(bytes);
	if (header->depth > detail::MOST_DEPTH) {
		return false;
	}
	for (;;) {
		if (header->magic != EXTENT_MAGIC || header->count > header->capacity
			|| sizeof(ExtentHeader) + std::size_t{header->capacity} * sizeof(Extent) > bytes.size()) {
			return false;
		}
		if (header->depth == 0) {
			break;
		}
		const auto *const index = detail::entry_for<ExtentIndex>(bytes, header->count, file_block, next);
		if (index == nullptr) {
			run = Run{0, static_cast<std::uint32_t>(std::min<std::uint64_t>(next - file_block, 0xFFFFFFFF)), true};
			return true;
		}
		if (block == nullptr && (block = make_block()) == nullptr) {
			return false;
		}
		const std::uint32_t depth = header->depth;	// (index and header are in block, which is read over)
		if (!read_metadata(wide(index->child_high, index->child_low), 0, bytes_of(block))) {
			return false;
		}
		bytes = bytes_of(block);
		header = view_of<ExtentHeader>(bytes);
		if (header->depth != depth - 1 || (layout_.has_checksums && !checksums::is_good_extent_block(seed, bytes))) {
			return false;
		}
	}
	if (const auto *const extent = detail::entry_for<Extent>(bytes, header->count, file_block, next); extent != nullptr) {
		const auto length = extent->block_count();
		const std::uint32_t into = file_block - extent->file_block;
		if (into < length) {
			run = Run{extent->start() + into, length - into, extent->is_reserved()};
			return true;
		}
	}
	run = Run{0, static_cast<std::uint32_t>(std::min<std::uint64_t>(next - file_block, 0xFFFFFFFF)), true};
	return true;
}

bool Reader::read_content(const Node &node, const std::uint64_t offset, const std::span<std::byte> out,
	const bool is_metadata)
{
	std::size_t done = 0;
	while (done < out.size()) {
		const std::uint64_t at = offset + done;
		const std::uint64_t file_block = at / layout_.block_size;
		const auto in_block = static_cast<std::uint32_t>(at % layout_.block_size);
		const std::size_t left = out.size() - done;
		Run run;
		if (file_block > 0xFFFFFFFF || !run_at(node, static_cast<std::uint32_t>(file_block), run)) {
			return false;
		}
		if (run.is_zeros) {
			const auto size = static_cast<std::size_t>(std::min<std::uint64_t>(std::uint64_t{run.length} * layout_.block_size - in_block, left));
			std::memset(out.data() + done, 0, size);
			done += size;
		} else if (!is_metadata && in_block == 0 && left >= layout_.block_size) {
			const auto blocks = static_cast<std::uint32_t>(std::min<std::size_t>(run.length, left / layout_.block_size));
			const std::size_t size = std::size_t{blocks} * layout_.block_size;
			if (!read_blocks(run.start, blocks, out.subspan(done, size))) {
				return false;
			}
			done += size;
		} else {
			const std::size_t size = std::min<std::size_t>(layout_.block_size - in_block, left);
			const auto piece = out.subspan(done, size);
			if (!(is_metadata ? read_metadata(run.start, in_block, piece) : read_part(run.start, in_block, piece))) {
				return false;
			}
			done += size;
		}
	}
	return true;
}

bool Reader::read(const Node &node, const std::uint64_t offset, const std::span<char> out, std::uint32_t &done)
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

bool Reader::target(const Node &link, std::string &target)
{
	const auto size = link.inode.size();
	if (link.inode.kind() != FileKind::LINK || size >= layout_.block_size) {
		return false;
	}
	if (size < CONTENT_SIZE) {
		target.assign(reinterpret_cast<const char *>(link.inode.content), static_cast<std::size_t>(size));
		return true;
	}
	target.resize(static_cast<std::size_t>(size));
	return read_content(link, 0, std::as_writable_bytes(std::span{target}), true);
}

bool Reader::read_directory_block(const Node &directory, const std::uint32_t file_block, const std::span<std::byte> bytes,
	std::uint64_t &at)
{
	Run run;
	if (!run_at(directory, file_block, run) || run.is_zeros || !read_metadata(run.start, 0, bytes)) {
		return false;
	}
	at = run.start;
	return !layout_.has_checksums || checksums::is_good_directory_block(seed_of(directory), bytes,
		(directory.inode.flags & HASHED_DIRECTORY) != 0, file_block == 0);
}

std::uint32_t Reader::hash_limit(const std::uint32_t start) const
{
	return (layout_.block_size - start - (layout_.has_checksums ? static_cast<std::uint32_t>(sizeof(HashTail)) : 0)) / HASH_ENTRY_SIZE;
}

bool Reader::hash_root(const Node &directory, const std::span<std::byte> bytes, HashRoot &root)
{
	std::uint64_t at = 0;
	if (!read_directory_block(directory, 0, bytes, at)) {
		return false;
	}
	root = record_of<HashRoot>(bytes);
	return root.hash_version <= MOST_HASH_VERSION && root.info_length == detail::HASH_INFO_LENGTH
		&& root.levels <= MOST_HASH_LEVELS && root.flags == 0;
}

std::uint32_t Reader::hash_of(const HashRoot &root, const std::string_view name) const
{
	return ext4::hash_of(name, static_cast<HashVersion>(root.hash_version), layout_.is_hash_unsigned, layout_.hash_seed);
}

bool Reader::hash_step(const Node &directory, const std::uint32_t file_block, const std::uint32_t start,
	const std::span<std::byte> bytes, HashStep &step)
{
	std::uint64_t at = 0;
	if (!read_directory_block(directory, file_block, bytes, at)) {
		return false;
	}
	const auto &limits = *view_of<HashLimits>(bytes.subspan(start));
	step = HashStep{file_block, start, limits.limit, limits.count, 0};
	return limits.limit == hash_limit(start) && limits.count != 0 && limits.count <= limits.limit;
}

bool Reader::walk(const Node &directory, const std::uint32_t hash, HashPath &path, std::uint32_t &leaf)
{
	const auto block = make_block();
	HashRoot root;
	if (block == nullptr || !hash_root(directory, bytes_of(block), root)) {
		return false;
	}
	path.clear();
	leaf = 0;
	for (std::uint32_t level = 0; level <= root.levels; ++level) {
		HashStep step;
		if (!hash_step(directory, leaf, level == 0 ? HASH_ROOT_START : HASH_NODE_START, bytes_of(block), step)) {
			return false;
		}
		while (step.position + 1 < step.count && detail::hash_entry(bytes_of(block), step.start, step.position + 1).hash <= hash) {
			++step.position;
		}
		leaf = detail::hash_entry(bytes_of(block), step.start, step.position).block;
		path.push_back(step);
	}
	return true;
}

bool Reader::next_leaf(const Node &directory, const std::uint32_t hash, HashPath &path, std::uint32_t &leaf, bool &is_there)
{
	const auto block = make_block();
	if (block == nullptr) {
		return false;
	}
	is_there = false;
	auto level = path.size();
	while (level != 0 && path[level - 1].position + 1 == path[level - 1].count) {
		--level;
	}
	if (level == 0) {
		return true;	// that was the last one
	}
	auto &turn = path[level - 1];
	const auto start = turn.start;
	++turn.position;
	std::uint64_t at = 0;
	if (!read_directory_block(directory, turn.file_block, bytes_of(block), at)) {
		return false;
	}
	const auto &entry = detail::hash_entry(bytes_of(block), start, turn.position);
	if ((entry.hash & 1) == 0 || (entry.hash & ~1u) != hash) {
		return true;
	}
	leaf = entry.block;
	for (; level < path.size(); ++level) {
		if (!hash_step(directory, leaf, HASH_NODE_START, bytes_of(block), path[level])) {
			return false;
		}
		leaf = detail::hash_entry(bytes_of(block), HASH_NODE_START, 0).block;
	}
	is_there = true;
	return true;
}

Search Reader::find_in_block(const Node &directory, const std::uint32_t file_block, const std::string_view name,
	const std::span<std::byte> bytes, EntryPlace &place)
{
	std::uint64_t at = 0;
	if (!read_directory_block(directory, file_block, bytes, at)) {
		return Search::DAMAGED;
	}
	bool is_found = false;
	const auto is_it = [&](const DirectoryRecord &record, const std::string_view entry_name, const std::uint32_t offset) {
		place = EntryPlace{record.inode, file_block, offset};
		return record.inode != 0 && entry_name == name;
	};
	if (!each_record(bytes, 0, is_found, is_it)) {
		return Search::DAMAGED;
	}
	return is_found ? Search::FOUND : Search::ABSENT;
}

Search Reader::find(const Node &directory, const std::string_view name, EntryPlace &place)
{
	const auto block = make_block();
	const auto size = directory.inode.size();
	if (block == nullptr || !directory.is_directory() || size % layout_.block_size != 0) {
		return Search::DAMAGED;
	}
	HashRoot root;
	if (layout_.has_hashed_directories && (directory.inode.flags & HASHED_DIRECTORY) != 0 && name != "." && name != ".."
		&& hash_root(directory, bytes_of(block), root)) {
		const auto hash = hash_of(root, name);
		HashPath path;
		std::uint32_t leaf = 0;
		bool is_there = walk(directory, hash, path, leaf);
		if (!is_there) {
			return Search::DAMAGED;
		}
		while (is_there) {
			const auto result = find_in_block(directory, leaf, name, bytes_of(block), place);
			if (result != Search::ABSENT) {
				return result;
			}
			if (!next_leaf(directory, hash, path, leaf, is_there)) {
				return Search::DAMAGED;
			}
		}
		return Search::ABSENT;
	}
	for (std::uint64_t file_block = 0; file_block < size / layout_.block_size; ++file_block) {
		const auto result = find_in_block(directory, static_cast<std::uint32_t>(file_block), name, bytes_of(block), place);
		if (result != Search::ABSENT) {
			return result;
		}
	}
	return Search::ABSENT;
}

bool Reader::lookup(const std::string_view path, Node &found)
{
	return reach(path, nullptr, found) == Reached::FOUND;
}

Reached Reader::reach(std::string_view path, const Asker *const asker, Node &found)
{
	if (!node(ROOT_INODE, found)) {
		return Reached::ABSENT;
	}
	while (!path.empty()) {
		const auto slash = std::min(path.find('/'), path.size());
		const auto part = path.substr(0, slash);
		path.remove_prefix(std::min(slash + 1, path.size()));
		if (part.empty()) {
			continue;
		}
		if (asker != nullptr && found.is_directory() && !allows(found.inode, *asker, MAY_EXECUTE)) {
			return Reached::REFUSED;
		}
		EntryPlace place;
		if (find(found, part, place) != Search::FOUND || !node(place.inode, found)) {
			return Reached::ABSENT;
		}
	}
	return Reached::FOUND;
}

bool Reader::link_on(const std::string_view path, const Asker *const asker, const bool is_last_too, std::size_t &end, std::string &target)
{
	Node found;
	if (!node(ROOT_INODE, found)) {
		return false;
	}
	for (std::size_t start = 0; start < path.size(); start = end + 1) {
		end = std::min(path.find('/', start), path.size());
		if (end == start) {
			continue;
		}
		EntryPlace place;
		if (!found.is_directory() || (asker != nullptr && !allows(found.inode, *asker, MAY_EXECUTE))
			|| find(found, path.substr(start, end - start), place) != Search::FOUND || !node(place.inode, found)) {
			return false;
		}
		if (found.inode.kind() == FileKind::LINK) {
			return (end < path.size() || is_last_too) && this->target(found, target);
		}
	}
	return false;
}

bool Reader::entry(const Node &directory, const std::uint32_t index, Position &from, Node &found, std::string &name)
{
	const auto block = make_block();
	const auto size = directory.inode.size();
	if (block == nullptr || !directory.is_directory() || size % layout_.block_size != 0) {
		return false;
	}
	if (from.directory != directory.number || from.index > index || from.offset > size) {
		from = Position{directory.number, 0, 0};
	}
	auto passed = from.index;
	auto in_block = static_cast<std::uint32_t>(from.offset % layout_.block_size);
	for (std::uint64_t start = from.offset - in_block; start < size; start += layout_.block_size) {
		std::uint64_t place = 0;
		if (!read_directory_block(directory, static_cast<std::uint32_t>(start / layout_.block_size), bytes_of(block), place)) {
			return false;
		}
		std::uint32_t number = 0;
		bool is_found = false;
		const auto is_wanted = [&](const DirectoryRecord &record, const std::string_view entry_name, const std::uint32_t at) {
			if (record.inode == 0 || entry_name == "." || entry_name == ".." || passed++ != index) {
				return false;
			}
			from = Position{directory.number, index, start + at};
			number = record.inode;
			name = entry_name;
			return true;
		};
		if (!each_record(bytes_of(block), in_block, is_found, is_wanted)) {
			return false;
		}
		if (is_found) {
			if (!node(number, found)) {
				found = Node{number, {}};
			}
			return true;
		}
		in_block = 0;
	}
	return false;
}

} // namespace fs::ext4
