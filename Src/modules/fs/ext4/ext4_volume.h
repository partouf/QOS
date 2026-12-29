#pragma once
// An ext4 volume, read only (Docs/Ext4.md): opened on a BlockDevice at a
// given first sector, from then on read without a lock (each call has its
// own buffers). Everything read from the disk is checked before it is used,
// against its checksum too if the volume has them. Names are bytes, upper
// and lower case different.
#include "ext4/ext4_structures.h"

#include "qos/storage/block_device.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>

namespace fs::ext4 {

// Why a volume isn't opened
enum class Refusal : std::uint8_t {
	NONE,
	NO_SUPERBLOCK,		// not ext2, ext3 or ext4
	NOT_SUPPORTED,		// features this reader doesn't know, or none of ext4's (ext2, ext3)
	NEEDS_RECOVERY,		// its journal must be replayed first
	DAMAGED,		// a field that can't be right, or a wrong checksum
	PAST_THE_END,		// bigger than the partition
};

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

class Volume {
public:
	constexpr Volume() = default;

	// The volume at first_sector of device, at most sectors long. After
	// anything but NONE the volume can't be used.
	Refusal open(qos::storage::BlockDevice &device, std::uint32_t first_sector, std::uint32_t sectors);

	std::uint32_t first_sector() const { return first_sector_; }
	std::string_view label() const;
	std::uint32_t block_size() const { return block_size_; }
	std::uint64_t block_count() const { return blocks_; }
	std::uint64_t free_blocks() const { return free_blocks_; }	// as the superblock says

	// What path ("a/b/c" from the root, "" the root) names; a link itself,
	// not what it leads to, and no path goes through one
	bool lookup(std::string_view path, Node &node);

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

private:
	using Block = std::unique_ptr<std::byte[]>;

	// Consecutive blocks of a file: where they are, or zeros
	struct Run {
		std::uint64_t start;
		std::uint32_t length;
		bool is_zeros;
	};

	Refusal take_layout(const Superblock &superblock, std::uint32_t sectors);
	std::span<std::byte> bytes_of(const Block &block) const { return {block.get(), block_size_}; }
	Block make_block() const;	// nullptr: no memory
	bool are_in_volume(std::uint64_t first, std::uint32_t count) const;
	// Whole blocks, straight from the disk: a file's contents
	bool read_blocks(std::uint64_t first, std::uint32_t count, std::span<std::byte> out);
	// Bytes of one block, a sector at a time: those the module ata caches
	bool read_cached(std::uint64_t block, std::uint32_t offset, std::span<std::byte> out);
	bool node(std::uint32_t number, Node &node);
	// The blocks from file_block on, as many as follow each other
	bool run_at(const Node &node, std::uint32_t file_block, Run &run);
	// is_cached: whole blocks through ata's cache too (directories)
	bool read_content(const Node &node, std::uint64_t offset, std::span<std::byte> out, bool is_cached);
	// take(inode number, name, its offset) for each entry from
	// offset (an entry's, or a block's start) on, until it returns true:
	// whether it did
	template <typename Take>
	bool find_entry(const Node &directory, std::uint64_t offset, Take take);

	qos::storage::BlockDevice *device_ = nullptr;
	std::uint32_t first_sector_ = 0;
	std::uint32_t block_size_ = 0;
	std::uint64_t blocks_ = 0;
	std::uint64_t free_blocks_ = 0;
	std::uint32_t first_data_block_ = 0;
	std::uint32_t blocks_per_group_ = 0;
	std::uint32_t inodes_ = 0;
	std::uint32_t inodes_per_group_ = 0;
	std::uint32_t inode_size_ = 0;
	std::uint32_t descriptor_size_ = 0;
	std::uint32_t seed_ = 0;	// checksums::volume_seed
	bool has_checksums_ = false;
	char label_[16] = {};
};

} // namespace fs::ext4
