#pragma once
// Reading an ext4 volume (Docs/Ext4.md): inodes, extent trees, directories.
// Where the blocks come from is the derived class's: Volume
// (ext4_volume.h) gives those of the disk and of its running transaction,
// Change (ext4_change.h) its own over them. Everything is checked before it
// is used, against its checksum too if the volume has them. Names are
// bytes, upper and lower case different.
#include "ext4/ext4_structures.h"

#include "ext4/ext4_hash.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fs::ext4 {

// Where things are, from the superblock
struct Layout {
	std::uint32_t block_size = 0;
	std::uint64_t blocks = 0;
	std::uint32_t first_data_block = 0;
	std::uint32_t blocks_per_group = 0;
	std::uint32_t groups = 0;
	std::uint32_t inodes = 0;
	std::uint32_t inodes_per_group = 0;
	std::uint32_t inode_size = 0;
	std::uint32_t descriptor_size = 0;
	std::uint32_t seed = 0;		// checksums::volume_seed
	bool has_checksums = false;

	// For names' hashes and for changes
	std::uint32_t first_inode = 0;		// the first that isn't the volume's own
	std::uint16_t extra_size = 0;		// Inode::extra_size of a new one
	std::uint16_t reserved_descriptor_blocks = 0;
	bool has_sparse_superblocks = false;
	bool has_hashed_directories = false;
	bool has_many_subdirectories = false;
	bool is_hash_unsigned = false;
	std::uint8_t hash_version = 0;		// a new directory's
	std::array<std::uint32_t, 4> hash_seed{};

	// Where group's descriptor is
	std::uint64_t descriptor_block(const std::uint32_t group) const
	{
		return first_data_block + 1 + std::uint64_t{group} * descriptor_size / block_size;
	}
	std::uint32_t descriptor_offset(const std::uint32_t group) const
	{
		return static_cast<std::uint32_t>(std::uint64_t{group} * descriptor_size % block_size);
	}
	std::uint64_t superblock_block() const { return SUPERBLOCK_OFFSET / block_size; }
	std::uint32_t superblock_offset() const { return SUPERBLOCK_OFFSET % block_size; }
};

constexpr std::uint32_t MOST_DESCRIPTOR_SIZE = 1024;	// (a power of two; 64 is what there is)
constexpr std::uint32_t MOST_HASH_LEVELS = 1;		// index blocks below the root, without LARGE_DIRECTORIES

using Block = std::unique_ptr<std::byte[]>;	// Layout::block_size bytes

// A file, directory, link, ... of the volume
struct Node {
	std::uint32_t number = 0;
	Inode inode{};

	bool is_directory() const { return inode.kind() == FileKind::DIRECTORY; }
	std::uint32_t modified() const;	// seconds since 1970; 0 before it, at most 2^32 - 1
};

// Where a listing goes on: entry index of the directory is the first one at
// or after offset
struct Position {
	std::uint32_t directory = 0;	// its inode's number; 0: nowhere yet
	std::uint32_t index = 0;
	std::uint64_t offset = 0;
};

// Consecutive blocks of a file: where they are, or zeros
struct Run {
	std::uint64_t start;	// 0: nowhere, a hole
	std::uint32_t length;
	bool is_zeros;		// a hole, or reserved blocks nothing was written to
};

// Where a directory's entry is
struct EntryPlace {
	std::uint32_t inode;
	std::uint32_t file_block;	// of the directory
	std::uint32_t offset;		// in that block
};

enum class Search : std::uint8_t {
	FOUND,
	ABSENT,
	DAMAGED,	// it can't be said
};

struct Asker;	// ext4_access.h

enum class Reached : std::uint8_t {
	FOUND,
	ABSENT,
	REFUSED,	// a directory on the way isn't the asker's to go through
};

class Reader {
public:
	const Layout &layout() const { return layout_; }

	bool node(std::uint32_t number, Node &node);

	// What path ("a/b/c" from the root, "" the root) names; a link itself,
	// not what it leads to, and no path goes through one
	bool lookup(std::string_view path, Node &node);
	// The same on behalf of asker (nullptr: nobody's rights are looked at)
	Reached reach(std::string_view path, const Asker *asker, Node &node);
	// The first link on path that asker can reach (at path's end only if
	// is_last_too): its target, and where in path its name ends
	bool link_on(std::string_view path, const Asker *asker, bool is_last_too, std::size_t &end, std::string &target);
	Search find(const Node &directory, std::string_view name, EntryPlace &place);

	// Up to out.size() bytes of the regular file node from offset into out;
	// done says how many: fewer at its end, 0 from there on
	bool read(const Node &node, std::uint64_t offset, std::span<char> out, std::uint32_t &done);

	// Entry index of directory, without "." and ".."; false past the last. An
	// entry whose inode can't be read has a node with only its number. from:
	// where to start looking if it is of this directory and not past index;
	// then the entry's own place (the next call often asks for it again,
	// with more room for its name)
	bool entry(const Node &directory, std::uint32_t index, Position &from, Node &node, std::string &name);

	// The link node's target
	bool target(const Node &link, std::string &target);

	// The blocks from file_block on, as many as follow each other
	bool run_at(const Node &node, std::uint32_t file_block, Run &run);

protected:
	Reader() = default;
	explicit Reader(const Layout &layout) : layout_{layout} {}
	~Reader() = default;

	// Bytes of one block of metadata
	virtual bool read_metadata(std::uint64_t block, std::uint32_t offset, std::span<std::byte> out) = 0;
	// Whole blocks of a file's contents
	virtual bool read_blocks(std::uint64_t first, std::uint32_t count, std::span<std::byte> out) = 0;
	// Bytes of one block of a file's contents
	virtual bool read_part(std::uint64_t block, std::uint32_t offset, std::span<std::byte> out) = 0;

	bool are_in_volume(std::uint64_t first, std::uint32_t count) const;
	std::span<std::byte> bytes_of(const Block &block) const { return {block.get(), layout_.block_size}; }
	Block make_block() const;	// nullptr: no memory
	std::uint32_t seed_of(const Node &node) const;	// checksums::inode_seed

	bool group(std::uint32_t number, GroupDescriptor &descriptor);
	// Where an inode's record is
	bool place_of(std::uint32_t number, std::uint64_t &block, std::uint32_t &offset);
	// Block file_block of directory into bytes, checked; at: where it is
	bool read_directory_block(const Node &directory, std::uint32_t file_block, std::span<std::byte> bytes, std::uint64_t &at);
	// take(record, its name, its offset in bytes) for each record, unused
	// ones too, from offset in_block of a directory's block on until it
	// returns true (is_taken); false if the block is damaged. A hash
	// index's blocks look like unused records.
	template <typename Take>
	bool each_record(std::span<const std::byte> bytes, std::uint32_t in_block, bool &is_taken, Take take) const;

	// The way through a hashed directory's index: a step per level, the
	// root's first
	struct HashStep {
		std::uint32_t file_block;
		std::uint32_t start;	// of its entries: HASH_ROOT_START or HASH_NODE_START
		std::uint32_t limit;
		std::uint32_t count;
		std::uint32_t position;	// the entry followed
	};
	using HashPath = std::vector<HashStep>;
	std::uint32_t hash_limit(std::uint32_t start) const;	// entries a block has room for
	// bytes gets the root block; false: an index not known here, or damaged
	bool hash_root(const Node &directory, std::span<std::byte> bytes, HashRoot &root);
	std::uint32_t hash_of(const HashRoot &root, std::string_view name) const;
	// The leaf block for hash
	bool walk(const Node &directory, std::uint32_t hash, HashPath &path, std::uint32_t &leaf);

	Layout layout_;

private:
	bool read_content(const Node &node, std::uint64_t offset, std::span<std::byte> out, bool is_metadata);
	bool hash_step(const Node &directory, std::uint32_t file_block, std::uint32_t start, std::span<std::byte> bytes, HashStep &step);
	// The leaf after path's, if hash goes on there (is_there)
	bool next_leaf(const Node &directory, std::uint32_t hash, HashPath &path, std::uint32_t &leaf, bool &is_there);
	Search find_in_block(const Node &directory, std::uint32_t file_block, std::string_view name, std::span<std::byte> bytes,
		EntryPlace &place);
};

// What Reader and Change (ext4_change.h) both need of a record
std::uint32_t length_of(const DirectoryRecord &record, std::uint32_t block_size);

template <typename Take>
bool Reader::each_record(const std::span<const std::byte> bytes, const std::uint32_t in_block, bool &is_taken, Take take) const
{
	is_taken = false;
	for (std::uint32_t at = in_block; at < bytes.size();) {
		if (bytes.size() - at < sizeof(DirectoryRecord)) {
			return false;
		}
		const auto &record = *view_of<DirectoryRecord>(bytes.subspan(at));
		const auto length = length_of(record, layout_.block_size);
		if (length < sizeof(DirectoryRecord) + record.name_length || length % 4 != 0 || length > bytes.size() - at) {
			return false;
		}
		const std::string_view name{reinterpret_cast<const char *>(bytes.data()) + at + sizeof(DirectoryRecord), record.name_length};
		if (take(record, name, at)) {
			is_taken = true;
			return true;
		}
		at += length;
	}
	return true;
}

} // namespace fs::ext4
