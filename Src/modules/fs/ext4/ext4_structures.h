#pragma once
// ext4's structures on the disk, as far as fs uses them (Docs/Ext4.md).
// Little-endian, every field on its natural boundary. A record on the disk
// can be shorter than its struct (a group descriptor of 32 bytes, an inode
// of 128: record_of gives zeros for the rest) or longer; checksums are over
// the record (ext4_checksums.h).
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <type_traits>

namespace fs::ext4 {

constexpr std::uint32_t SUPERBLOCK_OFFSET = 1024;	// bytes, whatever the block size
constexpr std::uint16_t SUPERBLOCK_MAGIC = 0xEF53;
constexpr std::uint16_t EXTENT_MAGIC = 0xF30A;
constexpr std::uint32_t ROOT_INODE = 2;

// A number the disk has in two halves
constexpr std::uint64_t wide(const std::uint32_t high, const std::uint32_t low)
{
	return std::uint64_t{high} << 32 | low;
}

// Superblock::incompatible: a volume with a bit not known here isn't read
namespace incompatible {
constexpr std::uint32_t FILE_TYPE = 0x2;	// directory entries have a type
constexpr std::uint32_t RECOVER = 0x4;		// the journal must be replayed first
constexpr std::uint32_t EXTENTS = 0x40;
constexpr std::uint32_t WIDE = 0x80;		// 64-bit block numbers
constexpr std::uint32_t FLEXIBLE_GROUPS = 0x200;
constexpr std::uint32_t CHECKSUM_SEED = 0x2000;	// Superblock::checksum_seed counts
} // namespace incompatible

// Superblock::compatible: what is not known doesn't matter
namespace compatible {
constexpr std::uint32_t JOURNAL = 0x4;
constexpr std::uint32_t HASHED_DIRECTORIES = 0x20;
constexpr std::uint32_t SPARSE_SUPERBLOCKS_2 = 0x200;
} // namespace compatible

// Superblock::read_only_compatible: with a bit not known, reading is fine
// but writing isn't
namespace read_only_compatible {
constexpr std::uint32_t SPARSE_SUPERBLOCKS = 0x1;	// copies only in groups 0, 1 and powers of 3, 5, 7
constexpr std::uint32_t LARGE_FILES = 0x2;
constexpr std::uint32_t HUGE_FILES = 0x8;
constexpr std::uint32_t MANY_SUBDIRECTORIES = 0x20;	// a directory's links 1: too many to count
constexpr std::uint32_t EXTRA_INODE_SIZE = 0x40;
constexpr std::uint32_t METADATA_CHECKSUMS = 0x400;
} // namespace read_only_compatible

struct Superblock {
	std::uint32_t inodes;
	std::uint32_t blocks_low;
	std::uint32_t reserved_blocks_low;
	std::uint32_t free_blocks_low;
	std::uint32_t free_inodes;
	std::uint32_t first_data_block;
	std::uint32_t log_block_size;		// 1024 << this
	std::uint32_t log_cluster_size;
	std::uint32_t blocks_per_group;
	std::uint32_t clusters_per_group;
	std::uint32_t inodes_per_group;
	std::uint32_t mounted;
	std::uint32_t written;
	std::uint16_t mounts;
	std::uint16_t most_mounts;
	std::uint16_t magic;
	std::uint16_t state;
	std::uint16_t on_errors;
	std::uint16_t unused_3e;
	std::uint32_t checked;			// by e2fsck, or made
	std::uint32_t unused_44[2];
	std::uint32_t revision;			// 0: nothing from first_inode on counts
	std::uint32_t unused_50;
	std::uint32_t first_inode;
	std::uint16_t inode_size;
	std::uint16_t group;			// this copy's
	std::uint32_t compatible;
	std::uint32_t incompatible;
	std::uint32_t read_only_compatible;
	std::uint8_t uuid[16];
	char label[16];				// zeros after it
	std::uint8_t unused_88[0xCE - 0x88];
	std::uint16_t reserved_descriptor_blocks;	// after the descriptors, wherever they are
	std::uint8_t journal_uuid[16];
	std::uint32_t journal_inode;
	std::uint32_t journal_device;
	std::uint32_t last_orphan;		// an inode still to be deleted or cut
	std::uint32_t hash_seed[4];
	std::uint8_t hash_version;
	std::uint8_t unused_fd;
	std::uint16_t descriptor_size;		// with WIDE
	std::uint32_t mount_options;
	std::uint32_t unused_104;
	std::uint32_t made;
	std::uint8_t unused_10c[0x150 - 0x10C];
	std::uint32_t blocks_high;
	std::uint32_t reserved_blocks_high;
	std::uint32_t free_blocks_high;
	std::uint16_t least_extra_size;
	std::uint16_t wanted_extra_size;
	std::uint32_t flags;
	std::uint8_t unused_164[0x175 - 0x164];
	std::uint8_t checksum_kind;		// 1: CRC-32C, the only one
	std::uint8_t unused_176[0x270 - 0x176];
	std::uint32_t checksum_seed;
	std::uint8_t unused_274[0x3FC - 0x274];
	std::uint32_t checksum;
};
static_assert(sizeof(Superblock) == 1024);
static_assert(offsetof(Superblock, magic) == 0x38 && offsetof(Superblock, revision) == 0x4C
	&& offsetof(Superblock, inode_size) == 0x58 && offsetof(Superblock, uuid) == 0x68
	&& offsetof(Superblock, label) == 0x78 && offsetof(Superblock, blocks_high) == 0x150
	&& offsetof(Superblock, journal_inode) == 0xE0 && offsetof(Superblock, hash_seed) == 0xEC
	&& offsetof(Superblock, descriptor_size) == 0xFE && offsetof(Superblock, flags) == 0x160
	&& offsetof(Superblock, on_errors) == 0x3C && offsetof(Superblock, made) == 0x108
	&& offsetof(Superblock, checksum_kind) == 0x175 && offsetof(Superblock, checksum_seed) == 0x270);

constexpr std::uint16_t STATE_CLEAN = 0x1;	// Superblock::state
constexpr std::uint16_t STATE_ERRORS = 0x2;
constexpr std::uint32_t UNSIGNED_HASH = 0x2;	// Superblock::flags

struct GroupDescriptor {	// the _high parts only in 64 bytes: without them the values are smaller
	std::uint32_t block_bitmap_low;
	std::uint32_t inode_bitmap_low;
	std::uint32_t inode_table_low;
	std::uint16_t free_blocks_low;
	std::uint16_t free_inodes_low;
	std::uint16_t directories_low;
	std::uint16_t flags;
	std::uint32_t unused_14;
	std::uint16_t block_bitmap_checksum_low;
	std::uint16_t inode_bitmap_checksum_low;
	std::uint16_t unused_inodes_low;
	std::uint16_t checksum;
	std::uint32_t block_bitmap_high;	// from here on only in 64 bytes
	std::uint32_t inode_bitmap_high;
	std::uint32_t inode_table_high;
	std::uint16_t free_blocks_high;
	std::uint16_t free_inodes_high;
	std::uint16_t directories_high;
	std::uint16_t unused_inodes_high;
	std::uint32_t unused_34;
	std::uint16_t block_bitmap_checksum_high;
	std::uint16_t inode_bitmap_checksum_high;
	std::uint32_t unused_3c;

	std::uint64_t block_bitmap() const { return wide(block_bitmap_high, block_bitmap_low); }
	std::uint64_t inode_bitmap() const { return wide(inode_bitmap_high, inode_bitmap_low); }
	std::uint64_t inode_table() const { return wide(inode_table_high, inode_table_low); }
	std::uint32_t free_blocks() const { return std::uint32_t{free_blocks_high} << 16 | free_blocks_low; }
	std::uint32_t free_inodes() const { return std::uint32_t{free_inodes_high} << 16 | free_inodes_low; }
	std::uint32_t directories() const { return std::uint32_t{directories_high} << 16 | directories_low; }
	std::uint32_t unused_inodes() const { return std::uint32_t{unused_inodes_high} << 16 | unused_inodes_low; }
	void set_free_blocks(const std::uint32_t count) { split(count, free_blocks_high, free_blocks_low); }
	void set_free_inodes(const std::uint32_t count) { split(count, free_inodes_high, free_inodes_low); }
	void set_directories(const std::uint32_t count) { split(count, directories_high, directories_low); }
	void set_unused_inodes(const std::uint32_t count) { split(count, unused_inodes_high, unused_inodes_low); }
	void set_block_bitmap_checksum(const std::uint32_t crc) { split(crc, block_bitmap_checksum_high, block_bitmap_checksum_low); }
	void set_inode_bitmap_checksum(const std::uint32_t crc) { split(crc, inode_bitmap_checksum_high, inode_bitmap_checksum_low); }

private:
	static void split(const std::uint32_t value, std::uint16_t &high, std::uint16_t &low)
	{
		high = static_cast<std::uint16_t>(value >> 16);
		low = static_cast<std::uint16_t>(value);
	}
};
static_assert(sizeof(GroupDescriptor) == 64 && offsetof(GroupDescriptor, checksum) == 0x1E
	&& offsetof(GroupDescriptor, block_bitmap_checksum_high) == 0x38);

// GroupDescriptor::flags: the bitmap isn't on the disk yet
constexpr std::uint16_t NO_INODE_BITMAP = 0x1;
constexpr std::uint16_t NO_BLOCK_BITMAP = 0x2;
constexpr std::uint16_t INODE_TABLE_CLEARED = 0x4;	// (Linux clears one that isn't, when it mounts the volume)

// Inode::mode's top 4 bits
enum class FileKind : std::uint8_t {
	FIFO = 1,
	CHARACTER_DEVICE = 2,
	DIRECTORY = 4,
	BLOCK_DEVICE = 6,
	REGULAR = 8,
	LINK = 10,
	SOCKET = 12,
};

constexpr std::uint16_t EXECUTE_BITS = 0111;	// Inode::mode
constexpr std::uint32_t PERMISSION_BITS = 07777;	// Inode::mode without its kind

// Inode::flags
constexpr std::uint32_t UNCHANGEABLE = 0x10;
constexpr std::uint32_t ONLY_APPENDED_TO = 0x20;
constexpr std::uint32_t COUNTS_WHOLE_BLOCKS = 0x40000;	// blocks_low in blocks, not in 512 bytes
constexpr std::uint32_t HASHED_DIRECTORY = 0x1000;
constexpr std::uint32_t HAS_EXTENTS = 0x80000;

constexpr std::uint32_t INODE_BASE = 128;	// what every inode has; extra_size counts from here
constexpr std::uint32_t CONTENT_SIZE = 60;	// Inode::content

struct Inode {
	std::uint16_t mode;
	std::uint16_t user_low;
	std::uint32_t size_low;
	std::uint32_t accessed;
	std::uint32_t changed;
	std::uint32_t modified;
	std::uint32_t deleted;
	std::uint16_t group_low;
	std::uint16_t links;
	std::uint32_t blocks_low;
	std::uint32_t flags;
	std::uint32_t unused_24;
	std::uint8_t content[CONTENT_SIZE];	// the extent tree's root, or a short link's target
	std::uint32_t generation;
	std::uint32_t attributes_low;
	std::uint32_t size_high;
	std::uint32_t unused_70;
	std::uint16_t blocks_high;
	std::uint16_t attributes_high;
	std::uint16_t user_high;
	std::uint16_t group_high;
	std::uint16_t checksum_low;
	std::uint16_t unused_7e;
	std::uint16_t extra_size;		// from here on not in 128 bytes
	std::uint16_t checksum_high;
	std::uint32_t changed_extra;
	std::uint32_t modified_extra;		// low 2 bits: more of the seconds
	std::uint32_t accessed_extra;
	std::uint32_t created;
	std::uint32_t created_extra;
	std::uint32_t unused_98[2];

	FileKind kind() const { return static_cast<FileKind>(mode >> 12); }
	std::uint64_t size() const { return wide(size_high, size_low); }
	std::uint32_t user() const { return std::uint32_t{user_high} << 16 | user_low; }
	std::uint32_t group() const { return std::uint32_t{group_high} << 16 | group_low; }
	void set_user(const std::uint32_t user)
	{
		user_low = static_cast<std::uint16_t>(user);
		user_high = static_cast<std::uint16_t>(user >> 16);
	}
	void set_group(const std::uint32_t group)
	{
		group_low = static_cast<std::uint16_t>(group);
		group_high = static_cast<std::uint16_t>(group >> 16);
	}
	void set_size(const std::uint64_t size)
	{
		size_low = static_cast<std::uint32_t>(size);
		size_high = static_cast<std::uint32_t>(size >> 32);
	}
	// Whether the bytes up to end (from the inode's start) are there
	bool has_up_to(const std::size_t end) const { return INODE_BASE + extra_size >= end; }
};
static_assert(sizeof(Inode) == 0xA0 && offsetof(Inode, content) == 0x28 && offsetof(Inode, generation) == 0x64
	&& offsetof(Inode, attributes_high) == 0x76 && offsetof(Inode, created) == 0x90
	&& offsetof(Inode, checksum_low) == 0x7C && offsetof(Inode, checksum_high) == 0x82);

// A node of the extent tree: this, then capacity entries, count used: Extent
// at depth 0, else ExtentIndex; in a block of its own a checksum after them
struct ExtentHeader {
	std::uint16_t magic;
	std::uint16_t count;
	std::uint16_t capacity;
	std::uint16_t depth;
	std::uint32_t generation;
};

constexpr std::uint32_t MOST_BLOCKS_WRITTEN = 32768;	// Extent::length above it: reserved, reads as zeros

struct Extent {
	std::uint32_t file_block;
	std::uint16_t length;
	std::uint16_t start_high;
	std::uint32_t start_low;

	bool is_reserved() const { return length > MOST_BLOCKS_WRITTEN; }
	std::uint32_t block_count() const { return is_reserved() ? length - MOST_BLOCKS_WRITTEN : length; }
	std::uint64_t start() const { return wide(start_high, start_low); }
	std::uint64_t end() const { return std::uint64_t{file_block} + block_count(); }	// in the file
};

struct ExtentIndex {
	std::uint32_t file_block;
	std::uint32_t child_low;
	std::uint16_t child_high;
	std::uint16_t unused_a;
};
static_assert(sizeof(ExtentHeader) == 12 && sizeof(Extent) == 12 && sizeof(ExtentIndex) == 12);

// An entry of a directory: this, then its name; the next one is
// record_length on, the last one's reaches the block's end
struct DirectoryRecord {
	std::uint32_t inode;		// 0: unused
	std::uint16_t record_length;
	std::uint8_t name_length;
	std::uint8_t kind;
};
static_assert(sizeof(DirectoryRecord) == 8);

// The end of a directory block with checksums, looking like an unused entry
struct DirectoryTail {
	DirectoryRecord record;		// 0, 12, 0, TAIL_KIND
	std::uint32_t checksum;
};
constexpr std::uint8_t TAIL_KIND = 0xDE;
static_assert(sizeof(DirectoryTail) == 12);

// In a hashed directory's index blocks: how many index entries (8 bytes
// each, this the first of them) there is room for and there are
struct HashLimits {
	std::uint16_t limit;
	std::uint16_t count;
};
constexpr std::uint32_t HASH_ENTRY_SIZE = 8;
constexpr std::uint32_t HASH_ROOT_START = 0x20;	// where they start in the directory's first block
constexpr std::uint32_t HASH_NODE_START = 0x8;		// and in other index blocks

// After the limit entries, with checksums
struct HashTail {
	std::uint32_t reserved;
	std::uint32_t checksum;
};

// The first block of a hashed directory, before its index entries
struct HashRoot {
	DirectoryRecord self;
	std::uint8_t self_name[4];
	DirectoryRecord parent;		// its record_length: the rest of the block
	std::uint8_t parent_name[4];
	std::uint32_t reserved;
	std::uint8_t hash_version;
	std::uint8_t info_length;	// 8: from reserved on
	std::uint8_t levels;		// of index blocks below this one
	std::uint8_t flags;
};
static_assert(sizeof(HashRoot) == HASH_ROOT_START);

struct HashEntry {
	std::uint32_t hash;		// the first's: HashLimits
	std::uint32_t block;		// of the directory
};
static_assert(sizeof(HashEntry) == HASH_ENTRY_SIZE);

// A block of extended attributes, shared by users inodes
constexpr std::uint32_t ATTRIBUTES_MAGIC = 0xEA020000;
struct AttributesHeader {
	std::uint32_t magic;
	std::uint32_t users;
	std::uint32_t blocks;
	std::uint32_t hash;
	std::uint32_t checksum;
	std::uint32_t reserved[3];
};
static_assert(sizeof(AttributesHeader) == 32);

// value over the start of record, as much as fits
template <typename T>
void put_record(const std::span<std::byte> record, const T &value)
{
	static_assert(std::is_trivially_copyable_v<T>);
	if (record.size() >= sizeof(T)) {	// most: a few moves instead of a call
		__builtin_memcpy(record.data(), &value, sizeof(T));
	} else {
		std::memcpy(record.data(), &value, record.size());
	}
}

// A T from the start of record, zeros for what record is too short for: for
// records that can be shorter than T, or a value needed longer than record
template <typename T>
T record_of(const std::span<const std::byte> record)
{
	static_assert(std::is_trivially_copyable_v<T>);
	T value{};
	if (record.size() >= sizeof(T)) {
		__builtin_memcpy(&value, record.data(), sizeof(T));
	} else {
		std::memcpy(&value, record.data(), record.size());
	}
	return value;
}

// The T at the start of record itself, not a copy; nullptr: record is too
// short for one
template <typename T>
const T *view_of(const std::span<const std::byte> record)
{
	return record.size() < sizeof(T) ? nullptr : std::start_lifetime_as<T>(static_cast<const void *>(record.data()));
}

template <typename T>
T *view_of(const std::span<std::byte> record)
{
	return record.size() < sizeof(T) ? nullptr : std::start_lifetime_as<T>(static_cast<void *>(record.data()));
}

// The count Ts in a row at its start; empty: record is too short for them
template <typename T>
std::span<const T> views_of(const std::span<const std::byte> record, const std::size_t count)
{
	if (count == 0 || count > record.size() / sizeof(T)) {
		return {};
	}
	return {std::start_lifetime_as_array<T>(static_cast<const void *>(record.data()), count), count};
}

} // namespace fs::ext4
