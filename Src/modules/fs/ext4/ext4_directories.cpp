// The entries of an ext4 directory changed (ext4_change.h). A directory of
// one block becomes a hashed one when it is full, as on Linux, if the
// volume has them.
#include "ext4/ext4_change.h"

#include "ext4/ext4_checksums.h"
#include "ext4/ext4_reader.h"
#include "ext4/ext4_structures.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fs::ext4::detail {

constexpr std::uint32_t MOST_SPLITS = 16;	// for one name
constexpr std::uint32_t DOT_LENGTH = 12;

std::uint32_t space_for(const std::size_t name_length)
{
	return static_cast<std::uint32_t>((sizeof(DirectoryRecord) + name_length + 3) / 4 * 4);
}

// What of an entry's length it needs itself
std::uint32_t space_used(const DirectoryRecord &record)
{
	return record.inode != 0 ? space_for(record.name_length) : 0;
}

// DirectoryRecord::record_length for length (length_of's other way)
std::uint16_t stored_length(const std::uint32_t length)
{
	return static_cast<std::uint16_t>(std::min(length, 0xFFFFu));
}

// DirectoryRecord::kind
std::uint8_t kind_of(const FileKind kind)
{
	switch (kind) {
	case FileKind::REGULAR: return 1;
	case FileKind::DIRECTORY: return 2;
	case FileKind::CHARACTER_DEVICE: return 3;
	case FileKind::BLOCK_DEVICE: return 4;
	case FileKind::FIFO: return 5;
	case FileKind::SOCKET: return 6;
	case FileKind::LINK: return 7;
	}
	return 0;
}

void put_name(const std::span<std::byte> record, const DirectoryRecord &header, const std::string_view name)
{
	put_record(record, header);
	std::memcpy(record.data() + sizeof(DirectoryRecord), name.data(), name.size());
}

} // namespace fs::ext4::detail

namespace fs::ext4 {

struct Change::Moved {
	std::uint32_t hash;
	std::uint32_t inode;
	std::uint8_t kind;
	std::string name;
};

std::uint32_t Change::entries_end() const
{
	return layout_.block_size - (layout_.has_checksums ? static_cast<std::uint32_t>(sizeof(DirectoryTail)) : 0);
}

bool Change::find_room(const std::span<const std::byte> block, const std::size_t name_length, std::uint32_t &at) const
{
	const auto needed = detail::space_for(name_length);
	bool is_found = false;
	const auto has_room = [&](const DirectoryRecord &record, std::string_view, const std::uint32_t offset) {
		at = offset;
		const auto length = length_of(record, layout_.block_size);
		const auto used = detail::space_used(record);
		return length >= used && length - used >= needed;
	};
	return each_record(block.first(entries_end()), 0, is_found, has_room) && is_found;
}

// In the space after the entry at at, or in its place if it is unused (find_room)
void Change::put_entry(const std::span<std::byte> block, const std::uint32_t at, const std::string_view name, const std::uint32_t number,
	const FileKind kind) const
{
	auto &record = *view_of<DirectoryRecord>(block.subspan(at));
	const auto length = length_of(record, layout_.block_size);
	const auto used = detail::space_used(record);
	if (used != 0) {
		record.record_length = detail::stored_length(used);
	}
	detail::put_name(block.subspan(at + used), DirectoryRecord{number, detail::stored_length(length - used),
		static_cast<std::uint8_t>(name.size()), detail::kind_of(kind)}, name);
}

void Change::seal_entries(const Node &directory, const std::span<std::byte> block) const
{
	if (layout_.has_checksums) {
		checksums::seal_directory_block(seed_of(directory), block);
	}
}

void Change::seal_index(const Node &directory, const std::span<std::byte> block, const std::uint32_t start) const
{
	if (layout_.has_checksums) {
		checksums::seal_hash_block(seed_of(directory), block, start);
	}
}

bool Change::edit_directory_block(const Node &directory, const std::uint32_t file_block, std::span<std::byte> &bytes)
{
	auto block = make_block();
	std::uint64_t at = 0;
	if (block == nullptr || !read_directory_block(directory, file_block, bytes_of(block), at)) {
		return false;
	}
	bytes = edit(at, std::move(block));
	return true;
}

Result Change::insert(Node &directory, const std::string_view name, const std::uint32_t number, const FileKind kind)
{
	const auto size = directory.inode.size();
	if (size == 0 || size % layout_.block_size != 0) {
		return Result::FAILED;
	}
	touch(directory);
	if ((directory.inode.flags & HASHED_DIRECTORY) != 0) {
		return insert_hashed(directory, name, number, kind);
	}
	auto block = make_block();
	if (block == nullptr) {
		return Result::FAILED;
	}
	std::uint32_t room = 0;
	const auto blocks = size / layout_.block_size;
	for (std::uint64_t file_block = 0; file_block < blocks; ++file_block) {
		std::uint64_t at = 0;
		if (!read_directory_block(directory, static_cast<std::uint32_t>(file_block), bytes_of(block), at)) {
			return Result::FAILED;
		}
		if (!find_room(bytes_of(block), name.size(), room)) {
			continue;
		}
		const auto changed = edit(at, std::move(block));
		put_entry(changed, room, name, number, kind);
		seal_entries(directory, changed);
		return store(directory) ? Result::DONE : Result::FAILED;
	}
	if (blocks == 1 && layout_.has_hashed_directories) {
		const auto result = make_hashed(directory);
		return result == Result::DONE ? insert_hashed(directory, name, number, kind) : result;
	}
	std::uint32_t file_block = 0;
	std::uint64_t at = 0;
	if (const auto result = append_block(directory, file_block, at); result != Result::DONE) {
		return result;
	}
	const auto added = fresh(at);
	if (added.empty()) {
		return Result::FAILED;
	}
	put_record(added, DirectoryRecord{0, detail::stored_length(entries_end()), 0, 0});
	put_entry(added, 0, name, number, kind);
	seal_entries(directory, added);
	return store(directory) ? Result::DONE : Result::FAILED;
}

void Change::pack(const std::span<std::byte> block, const std::span<const Moved> entries) const
{
	std::memset(block.data(), 0, block.size());
	std::uint32_t at = 0;
	for (std::size_t i = 0; i < entries.size(); ++i) {
		const auto &entry = entries[i];
		const auto length = i + 1 == entries.size() ? entries_end() - at : detail::space_for(entry.name.size());
		detail::put_name(block.subspan(at), DirectoryRecord{entry.inode, detail::stored_length(length),
			static_cast<std::uint8_t>(entry.name.size()), entry.kind}, entry.name);
		at += length;
	}
}

// The entries of its one block to a second, the first the index's root
Result Change::make_hashed(Node &directory)
{
	std::span<std::byte> first;
	if (!edit_directory_block(directory, 0, first)) {
		return Result::FAILED;
	}
	std::vector<Moved> entries;
	std::uint32_t parent = 0;
	std::uint32_t seen = 0;
	bool is_as_expected = true;
	bool is_taken = false;
	const auto collect = [&](const DirectoryRecord &record, const std::string_view name, const std::uint32_t at) {
		if (seen++ == 0) {
			is_as_expected = name == "." && record.record_length == detail::DOT_LENGTH;
		} else if (at == detail::DOT_LENGTH) {
			is_as_expected = is_as_expected && name == "..";
			parent = record.inode;
		} else if (record.inode != 0) {
			entries.push_back(Moved{0, record.inode, record.kind, std::string{name}});
		}
		return false;
	};
	if (!each_record(first.first(entries_end()), 0, is_taken, collect) || !is_as_expected || parent == 0 || entries.empty()) {
		return Result::FAILED;
	}
	std::uint32_t leaf = 0;
	std::uint64_t leaf_at = 0;
	if (const auto result = append_block(directory, leaf, leaf_at); result != Result::DONE) {
		return result;
	}
	const auto leaf_bytes = fresh(leaf_at);
	if (leaf_bytes.empty()) {
		return Result::FAILED;
	}
	pack(leaf_bytes, entries);
	seal_entries(directory, leaf_bytes);

	const auto version = layout_.hash_version <= MOST_HASH_VERSION ? layout_.hash_version : static_cast<std::uint8_t>(HashVersion::HALF_MD4);
	HashRoot root{};
	root.self = DirectoryRecord{directory.number, detail::DOT_LENGTH, 1, detail::kind_of(FileKind::DIRECTORY)};
	root.self_name[0] = '.';
	root.parent = DirectoryRecord{parent, detail::stored_length(layout_.block_size - detail::DOT_LENGTH), 2,
		detail::kind_of(FileKind::DIRECTORY)};
	root.parent_name[0] = '.';
	root.parent_name[1] = '.';
	root.hash_version = version;
	root.info_length = sizeof(HashRoot) - offsetof(HashRoot, reserved);
	std::memset(first.data(), 0, first.size());
	put_record(first, root);
	put_record(first.subspan(HASH_ROOT_START + offsetof(HashEntry, block)), leaf);
	put_record(first.subspan(HASH_ROOT_START), HashLimits{static_cast<std::uint16_t>(hash_limit(HASH_ROOT_START)), 1});
	seal_index(directory, first, HASH_ROOT_START);
	directory.inode.flags |= HASHED_DIRECTORY;
	return store(directory) ? Result::DONE : Result::FAILED;
}

// Room is made where there is none, and the way through the index looked
// for again
Result Change::insert_hashed(Node &directory, const std::string_view name, const std::uint32_t number, const FileKind kind)
{
	auto block = make_block();
	HashRoot root;
	if (block == nullptr) {
		return Result::FAILED;
	}
	if (!layout_.has_hashed_directories || !hash_root(directory, bytes_of(block), root)) {
		return Result::REFUSED;
	}
	const auto hash = hash_of(root, name);
	for (std::uint32_t tries = 0; tries < detail::MOST_SPLITS; ++tries) {
		HashPath path;
		std::uint32_t leaf = 0;
		std::uint64_t at = 0;
		if (!walk(directory, hash, path, leaf) || !read_directory_block(directory, leaf, bytes_of(block), at)) {
			return Result::FAILED;
		}
		if (std::uint32_t room = 0; find_room(bytes_of(block), name.size(), room)) {
			const auto changed = edit(at, std::move(block));
			put_entry(changed, room, name, number, kind);
			seal_entries(directory, changed);
			return store(directory) ? Result::DONE : Result::FAILED;
		}
		const auto result = path.back().count == path.back().limit ? make_index_room(directory, path)
			: split_leaf(directory, root, path.back(), leaf);
		if (result != Result::DONE) {
			return result;
		}
	}
	return Result::FAILED;
}

// The entries with the higher hashes to a block of their own
Result Change::split_leaf(Node &directory, const HashRoot &root, const HashStep &step, const std::uint32_t leaf)
{
	std::span<std::byte> lower;
	if (!edit_directory_block(directory, leaf, lower)) {
		return Result::FAILED;
	}
	std::vector<Moved> entries;
	std::uint32_t total = 0;
	bool is_taken = false;
	const auto collect = [&](const DirectoryRecord &record, const std::string_view name, std::uint32_t) {
		if (record.inode != 0) {
			entries.push_back(Moved{hash_of(root, name), record.inode, record.kind, std::string{name}});
			total += detail::space_for(name.size());
		}
		return false;
	};
	if (!each_record(lower.first(entries_end()), 0, is_taken, collect)) {
		return Result::FAILED;
	}
	if (entries.size() < 2) {
		return Result::FAILED;	// (two of the longest names fit in the smallest block)
	}
	std::stable_sort(entries.begin(), entries.end(), [](const Moved &a, const Moved &b) { return a.hash < b.hash; });
	std::size_t split = 0;
	for (std::uint32_t kept = 0; split < entries.size() - 1 && (split == 0 || kept < total / 2); ++split) {
		kept += detail::space_for(entries[split].name.size());
	}
	std::uint32_t added = 0;
	std::uint64_t added_at = 0;
	if (const auto result = append_block(directory, added, added_at); result != Result::DONE) {
		return result;
	}
	const auto upper = fresh(added_at);
	if (upper.empty()) {
		return Result::FAILED;
	}
	const std::span<const Moved> all{entries};
	pack(lower, all.first(split));
	pack(upper, all.subspan(split));
	seal_entries(directory, lower);
	seal_entries(directory, upper);
	const std::uint32_t is_continued = entries[split].hash == entries[split - 1].hash ? 1 : 0;
	return insert_index(directory, step, HashEntry{entries[split].hash | is_continued, added}) && store(directory)
		? Result::DONE : Result::FAILED;
}

// entry after the one step followed; there is room
bool Change::insert_index(const Node &directory, const HashStep &step, const HashEntry entry)
{
	std::span<std::byte> bytes;
	if (step.count >= step.limit || !edit_directory_block(directory, step.file_block, bytes)) {
		return false;
	}
	const auto at = step.start + std::size_t{step.position + 1} * HASH_ENTRY_SIZE;
	const auto end = step.start + std::size_t{step.count} * HASH_ENTRY_SIZE;
	std::memmove(bytes.data() + at + HASH_ENTRY_SIZE, bytes.data() + at, end - at);
	put_record(bytes.subspan(at), entry);
	put_record(bytes.subspan(step.start), HashLimits{static_cast<std::uint16_t>(step.limit), static_cast<std::uint16_t>(step.count + 1)});
	seal_index(directory, bytes, step.start);
	return true;
}

// The last block of the index on path is full: split if the root has room
// for another one, else (the root is the full one) a level more
Result Change::make_index_room(Node &directory, const HashPath &path)
{
	const auto &top = path.front();
	const bool is_deeper = path.size() == 1;
	if (is_deeper ? path.size() > MOST_HASH_LEVELS : top.count == top.limit) {
		return Result::NO_SPACE;	// the largest directory there can be
	}
	std::uint32_t added = 0;
	std::uint64_t added_at = 0;
	if (const auto result = append_block(directory, added, added_at); result != Result::DONE) {
		return result;
	}
	const auto &full = path.back();
	std::span<std::byte> from;
	const auto to = fresh(added_at);
	if (to.empty() || !edit_directory_block(directory, full.file_block, from)) {
		return Result::FAILED;
	}
	const auto kept = is_deeper ? 0 : full.count / 2;
	const auto moved = full.count - kept;
	const auto limit = static_cast<std::uint16_t>(hash_limit(HASH_NODE_START));
	const auto first_moved = from.subspan(full.start + std::size_t{kept} * HASH_ENTRY_SIZE);
	const auto middle = view_of<HashEntry>(first_moved)->hash;
	put_record(to, DirectoryRecord{0, detail::stored_length(layout_.block_size), 0, 0});
	std::memcpy(to.data() + HASH_NODE_START, first_moved.data(), std::size_t{moved} * HASH_ENTRY_SIZE);
	put_record(to.subspan(HASH_NODE_START), HashLimits{limit, static_cast<std::uint16_t>(moved)});
	seal_index(directory, to, HASH_NODE_START);
	if (is_deeper) {
		++view_of<HashRoot>(from)->levels;
		put_record(from.subspan(full.start + offsetof(HashEntry, block)), added);
	}
	put_record(from.subspan(full.start), HashLimits{static_cast<std::uint16_t>(full.limit),
		static_cast<std::uint16_t>(is_deeper ? 1 : kept)});
	seal_index(directory, from, full.start);
	if (!is_deeper && !insert_index(directory, top, HashEntry{middle, added})) {
		return Result::FAILED;
	}
	return store(directory) ? Result::DONE : Result::FAILED;
}

bool Change::remove_entry(Node &directory, const EntryPlace &place)
{
	std::span<std::byte> bytes;
	if (!edit_directory_block(directory, place.file_block, bytes)) {
		return false;
	}
	std::uint32_t before = 0;
	bool has_before = false;
	bool is_found = false;
	const auto is_it = [&](const DirectoryRecord &, std::string_view, const std::uint32_t at) {
		if (at == place.offset) {
			return true;
		}
		before = at;
		has_before = true;
		return false;
	};
	if (!each_record(bytes, 0, is_found, is_it) || !is_found) {
		return false;
	}
	auto &record = *view_of<DirectoryRecord>(bytes.subspan(place.offset));
	if (has_before) {	// its space goes to the one before it
		auto &longer = *view_of<DirectoryRecord>(bytes.subspan(before));
		longer.record_length = detail::stored_length(length_of(longer, layout_.block_size) + length_of(record, layout_.block_size));
	} else {
		record.inode = 0;
	}
	seal_entries(directory, bytes);
	touch(directory);
	return store(directory);
}

bool Change::replace_entry(Node &directory, const EntryPlace &place, const std::uint32_t number, const FileKind kind)
{
	std::span<std::byte> bytes;
	if (!edit_directory_block(directory, place.file_block, bytes)) {
		return false;
	}
	auto &record = *view_of<DirectoryRecord>(bytes.subspan(place.offset));
	record.inode = number;
	record.kind = detail::kind_of(kind);
	seal_entries(directory, bytes);
	touch(directory);
	return store(directory);
}

bool Change::set_parent(const Node &directory, const std::uint32_t parent)
{
	EntryPlace place;
	std::span<std::byte> bytes;
	if (find(directory, "..", place) != Search::FOUND || place.file_block != 0 || !edit_directory_block(directory, 0, bytes)) {
		return false;
	}
	put_record(bytes.subspan(place.offset), parent);	// (the record's first field)
	if ((directory.inode.flags & HASHED_DIRECTORY) != 0) {
		seal_index(directory, bytes, HASH_ROOT_START);
	} else {
		seal_entries(directory, bytes);
	}
	return true;
}

bool Change::make_first_block(Node &directory, const std::uint32_t parent, const std::span<std::byte> block) const
{
	const auto kind = detail::kind_of(FileKind::DIRECTORY);
	detail::put_name(block, DirectoryRecord{directory.number, detail::DOT_LENGTH, 1, kind}, ".");
	detail::put_name(block.subspan(detail::DOT_LENGTH),
		DirectoryRecord{parent, detail::stored_length(entries_end() - detail::DOT_LENGTH), 2, kind}, "..");
	seal_entries(directory, block);
	return true;
}

Search Change::is_empty(const Node &directory)
{
	const auto block = make_block();
	const auto size = directory.inode.size();
	if (block == nullptr || size == 0 || size % layout_.block_size != 0) {
		return Search::DAMAGED;
	}
	for (std::uint64_t file_block = 0; file_block < size / layout_.block_size; ++file_block) {
		std::uint64_t at = 0;
		bool is_found = false;
		const auto is_entry = [](const DirectoryRecord &record, const std::string_view name, std::uint32_t) {
			return record.inode != 0 && name != "." && name != "..";
		};
		if (!read_directory_block(directory, static_cast<std::uint32_t>(file_block), bytes_of(block), at)
			|| !each_record(bytes_of(block), 0, is_found, is_entry)) {
			return Search::DAMAGED;
		}
		if (is_found) {
			return Search::FOUND;
		}
	}
	return Search::ABSENT;
}

// Whether directory is outer or somewhere below it
Search Change::is_inside(std::uint32_t directory, const std::uint32_t outer)
{
	for (std::uint32_t steps = 0; steps <= layout_.inodes; ++steps) {
		if (directory == outer) {
			return Search::FOUND;
		}
		if (directory == ROOT_INODE) {
			return Search::ABSENT;
		}
		Node node;
		EntryPlace place;
		if (!this->node(directory, node) || find(node, "..", place) != Search::FOUND) {
			return Search::DAMAGED;
		}
		directory = place.inode;
	}
	return Search::DAMAGED;
}

} // namespace fs::ext4
