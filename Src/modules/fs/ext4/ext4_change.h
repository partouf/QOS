#pragma once
// One change to an ext4 volume (a file made, written, removed, ...;
// Docs/Ext4.md), all of it or nothing: the metadata it changes stays here,
// over what the volume has, until finish() adds it to the volume's running
// transaction. A file's contents are written at once: into blocks nothing
// refers to yet, or over what they replace.
//
//   Change change{volume, now};
//   auto result = change.make("a/b", FileKind::REGULAR);
//   if (result == Result::DONE) {
//       result = change.finish();
//   }
//
// One at a time (Volume). In parts: ext4_change.cpp (the operations),
// ext4_allocation.cpp, ext4_file_blocks.cpp, ext4_directories.cpp.
#include "ext4/ext4_reader.h"
#include "ext4/ext4_volume.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <string_view>
#include <vector>

namespace fs::ext4 {

enum class Result : std::uint8_t {
	DONE,
	NOT_FOUND,
	EXISTS,
	REFUSED,	// not for such a file, name or place
	NO_SPACE,	// blocks or inodes; perhaps there is some after a commit (Volume::has_freed_blocks)
	FAILED,		// the disk, damage, no memory
};

// Whose a file is
struct Owner {
	std::uint32_t user;
	std::uint32_t group;
};

class Change final : public Reader {
public:
	// now: seconds since 1970, for the times of what changes
	Change(Volume &volume, std::uint32_t now);

	// A new empty file or directory, owner's (in a set-group directory the
	// group is that one's)
	Result make(std::string_view path, FileKind kind, Owner owner);
	// A symbolic link; its target may be anything
	Result make_link(std::string_view path, std::string_view target, Owner owner);
	// data into the file from offset, at most its size; done: how much of
	// it, less than all if the volume is full
	Result write(std::string_view path, std::uint64_t offset, std::span<const std::byte> data, std::uint32_t &done);
	// The file cut to size, at most what it is
	Result truncate(std::string_view path, std::uint64_t size);
	Result set_executable(std::string_view path, bool is_executable);
	// Of anything at path itself; permissions: PERMISSION_BITS
	Result set_ownership(std::string_view path, std::uint32_t permissions, Owner owner);
	// A file, link, ... or an empty directory
	Result remove(std::string_view path);
	// What is at to is replaced: a directory by a directory, if it is empty,
	// anything else by anything else
	Result rename(std::string_view from, std::string_view to);

	Result finish();

private:
	// Metadata as this change has it
	bool read_metadata(std::uint64_t block, std::uint32_t offset, std::span<std::byte> out) override;
	bool read_blocks(std::uint64_t first, std::uint32_t count, std::span<std::byte> out) override;
	bool read_part(std::uint64_t block, std::uint32_t offset, std::span<std::byte> out) override;
	// The block to be changed: as it is, or zeros (a new one); empty: it can't be
	std::span<std::byte> edit(std::uint64_t block);
	std::span<std::byte> edit(std::uint64_t block, Block &&as_it_is);	// (read already)
	std::span<std::byte> fresh(std::uint64_t block);

	// Inodes
	bool store(const Node &node);
	void stamp(std::uint32_t &seconds, std::uint32_t &extra) const;
	void stamp_changed(Node &node) const;	// its inode changed now
	void touch(Node &node) const;			// its contents too
	void add_blocks(Node &node, std::int64_t count) const;
	static bool may_change(const Node &node);
	Result new_node(FileKind kind, const Node &directory, Owner owner, Node &node);
	Result put_target(Node &link, std::string_view target);
	Result drop_link(Node &node);
	Result erase(Node &node);	// the inode and all it has
	Result drop_attributes(Node &node);
	bool add_directory_link(Node &directory, int count) const;

	// Allocation (ext4_allocation.cpp)
	struct Group {
		GroupDescriptor descriptor;
		Block block_bitmap;	// nullptr: not looked at
		Block inode_bitmap;
		bool is_changed = false;
		bool are_blocks_changed = false;
		bool are_inodes_changed = false;
	};
	Group *group_of(std::uint32_t number);
	bool load_block_bitmap(std::uint32_t number, Group &group);
	bool load_inode_bitmap(std::uint32_t number, Group &group);
	bool make_block_bitmap(std::uint32_t number, const Group &group, std::span<std::byte> bitmap) const;
	bool has_superblock(std::uint32_t group) const;
	std::uint32_t blocks_in(std::uint32_t group) const;
	// Up to wanted free blocks in a row, at goal if they are free there
	Result allocate(std::uint64_t goal, std::uint32_t wanted, std::uint64_t &start, std::uint32_t &count);
	void take(std::uint32_t number, Group &group, std::uint32_t bit, std::uint32_t count);
	bool free(std::uint64_t start, std::uint32_t count);
	Result allocate_inode(std::uint32_t near, bool is_directory, std::uint32_t &number);
	bool free_inode(std::uint32_t number, bool is_directory);
	bool store_groups();

	// A file's blocks (ext4_file_blocks.cpp)
	struct Tree {
		std::vector<Extent> extents;
		std::vector<std::uint64_t> leaves;	// the tree's own blocks
		std::vector<std::uint64_t> indexes;
	};
	bool load_tree(const Node &node, Tree &tree);
	bool load_entries(const Node &node, std::span<const std::byte> tree_node, Tree &tree);
	bool load_tree_node(const Node &node, std::uint64_t block, std::uint32_t depth, Tree &tree);
	Result store_tree(Node &node, Tree &tree);
	std::uint64_t goal_for(const Node &node, const Tree &tree, std::size_t next, std::uint32_t file_block) const;
	// Blocks of the file, now written or to be written
	struct Piece {
		std::uint32_t file_block;
		std::uint32_t count;
		std::uint64_t start;
		bool is_new;	// what isn't written must get zeros
	};
	// The next piece of file_block.., at most count blocks, allocated if they aren't there
	Result take_piece(Node &node, Tree &tree, std::uint32_t file_block, std::uint32_t count, Piece &piece);
	bool cut_tree(Node &node, Tree &tree, std::uint64_t blocks);
	bool write_piece(const Piece &piece, std::uint64_t offset, std::span<const std::byte> data);
	Result append_block(Node &directory, std::uint32_t &file_block, std::uint64_t &block);

	// Directories (ext4_directories.cpp)
	std::uint32_t entries_end() const;	// where a block's tail is
	// The entry whose space has room for a name in block; false: there is none
	bool find_room(std::span<const std::byte> block, std::size_t name_length, std::uint32_t &at) const;
	void put_entry(std::span<std::byte> block, std::uint32_t at, std::string_view name, std::uint32_t number, FileKind kind) const;
	void seal_entries(const Node &directory, std::span<std::byte> block) const;
	void seal_index(const Node &directory, std::span<std::byte> block, std::uint32_t start) const;
	Result insert(Node &directory, std::string_view name, std::uint32_t number, FileKind kind);
	Result insert_hashed(Node &directory, std::string_view name, std::uint32_t number, FileKind kind);
	Result make_hashed(Node &directory);
	struct Moved;	// an entry on its way to another block
	void pack(std::span<std::byte> block, std::span<const Moved> entries) const;
	Result split_leaf(Node &directory, const HashRoot &root, const HashStep &step, std::uint32_t leaf);
	Result make_index_room(Node &directory, const HashPath &path);
	bool insert_index(const Node &directory, const HashStep &step, HashEntry entry);
	bool edit_directory_block(const Node &directory, std::uint32_t file_block, std::span<std::byte> &bytes);
	bool remove_entry(Node &directory, const EntryPlace &place);
	bool replace_entry(Node &directory, const EntryPlace &place, std::uint32_t number, FileKind kind);
	bool set_parent(const Node &directory, std::uint32_t parent);
	bool make_first_block(Node &directory, std::uint32_t parent, std::span<std::byte> block) const;
	Search is_empty(const Node &directory);		// ABSENT: nothing in it
	Search is_inside(std::uint32_t directory, std::uint32_t outer);

	// path's directory and last name
	Result parent_of(std::string_view path, Node &directory, std::string_view &name);
	Result find_file(std::string_view path, Node &file);

	Volume &volume_;
	std::uint32_t now_;
	ChangedBlocks changed_;
	std::map<std::uint32_t, Group> groups_;
	GroupBits freed_;
	std::int64_t free_blocks_ = 0;	// more than before
	std::int64_t free_inodes_ = 0;
	bool has_large_file_ = false;
};

// operation(change) done and added to the running transaction; once more
// after a commit if only blocks freed in it would give it room
template <typename Operation>
Result apply(Volume &volume, const std::uint32_t now, Operation operation)
{
	const auto once = [&] {
		Change change{volume, now};
		const auto result = operation(change);
		return result == Result::DONE ? change.finish() : result;
	};
	const auto result = once();
	return result == Result::NO_SPACE && volume.has_freed_blocks() && volume.commit(now) ? once() : result;
}

} // namespace fs::ext4
