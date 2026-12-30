// A new ext4 volume (ext4_format.h)
#include "ext4_format.h"

#include "ext4/ext4_checksums.h"
#include "ext4/ext4_journal_structures.h"
#include "ext4/ext4_structures.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <vector>

namespace mkfs::ext4_format::detail {

namespace ext4 = fs::ext4;

constexpr std::uint32_t BLOCKS_PER_GROUP = BLOCK_SIZE * 8;
constexpr std::uint32_t INODES_PER_GROUP = 8192;
constexpr std::uint32_t INODE_SIZE = 256;
constexpr std::uint32_t TABLE_BLOCKS = INODES_PER_GROUP * INODE_SIZE / BLOCK_SIZE;
constexpr std::uint32_t DESCRIPTORS_PER_BLOCK = BLOCK_SIZE / sizeof(ext4::GroupDescriptor);
constexpr std::uint32_t LEAST_BLOCKS = 4096;
constexpr std::uint32_t LEAST_ROOM = 50;	// a last group with less left over isn't made

constexpr std::uint32_t JOURNAL_INODE = 8;
constexpr std::uint32_t LOST_AND_FOUND_INODE = 11;	// the first that isn't reserved
constexpr std::uint32_t LOST_AND_FOUND_BLOCKS = 4;	// e2fsck puts files there without having to make room
constexpr std::uint32_t DIRECTORY_BLOCKS = 1 + LOST_AND_FOUND_BLOCKS;
constexpr std::uint16_t EXTRA_SIZE = 32;

using Block = std::array<std::byte, BLOCK_SIZE>;

bool is_power_of(std::uint32_t number, const std::uint32_t base)
{
	while (number % base == 0) {
		number /= base;
	}
	return number == 1;
}

bool has_superblock(const std::uint32_t group)
{
	return group <= 1 || is_power_of(group, 3) || is_power_of(group, 5) || is_power_of(group, 7);
}

std::uint32_t divided_up(const std::uint32_t value, const std::uint32_t by)
{
	return value / by + (value % by != 0 ? 1 : 0);
}

// Where a group's parts are
struct Group {
	std::uint32_t start;
	std::uint32_t blocks;
	std::uint32_t block_bitmap;
	std::uint32_t inode_bitmap;
	std::uint32_t inode_table;
	std::uint32_t used;	// blocks from its start on
};

Group group_of(const Layout &layout, const std::uint32_t number)
{
	Group group{};
	group.start = number * BLOCKS_PER_GROUP;
	group.blocks = std::min(BLOCKS_PER_GROUP, layout.blocks - group.start);
	group.block_bitmap = group.start + (has_superblock(number) ? 1 + layout.descriptor_blocks : 0);
	group.inode_bitmap = group.block_bitmap + 1;
	group.inode_table = group.inode_bitmap + 1;
	const auto end = group.inode_table + TABLE_BLOCKS + (number == 0 ? DIRECTORY_BLOCKS + layout.journal_blocks : 0);
	group.used = end - group.start;
	return group;
}

std::uint32_t first_directory_block(const Layout &layout)
{
	return group_of(layout, 0).inode_table + TABLE_BLOCKS;
}

std::uint32_t first_journal_block(const Layout &layout)
{
	return first_directory_block(layout) + DIRECTORY_BLOCKS;
}

void set_bits(const std::span<std::byte> bitmap, const std::uint32_t from, const std::uint32_t to)
{
	for (auto bit = from; bit < to; ++bit) {
		bitmap[bit / 8] |= std::byte{1} << (bit % 8);
	}
}

template <typename T>
std::span<std::byte> record_at(Block &block, const std::size_t at)
{
	return std::span{block}.subspan(at, sizeof(T));
}

ext4::Superblock superblock_of(const Layout &layout, const Identity &identity, const std::uint32_t free_blocks)
{
	namespace incompatible = ext4::incompatible;
	namespace compatible = ext4::compatible;
	namespace read_only = ext4::read_only_compatible;
	constexpr std::uint32_t HAS_ATTRIBUTES = 0x8;		// compatible
	constexpr std::uint32_t SIGNED_HASH = 0x1;		// flags
	constexpr std::uint32_t HALF_MD4 = 1;
	constexpr std::uint32_t CONTINUE_AFTER_ERRORS = 1;
	constexpr std::uint32_t WITH_ATTRIBUTES = 0xC;		// mount options: extended attributes, ACLs
	constexpr std::uint8_t CRC32C = 1;
	ext4::Superblock superblock{};
	superblock.inodes = layout.groups * INODES_PER_GROUP;
	superblock.blocks_low = layout.blocks;
	superblock.free_blocks_low = free_blocks;
	superblock.free_inodes = superblock.inodes - LOST_AND_FOUND_INODE;
	superblock.log_block_size = 2;
	superblock.log_cluster_size = 2;
	superblock.blocks_per_group = BLOCKS_PER_GROUP;
	superblock.clusters_per_group = BLOCKS_PER_GROUP;
	superblock.inodes_per_group = INODES_PER_GROUP;
	superblock.written = identity.now;
	superblock.most_mounts = 0xFFFF;	// no check after so many
	superblock.magic = ext4::SUPERBLOCK_MAGIC;
	superblock.state = ext4::STATE_CLEAN;
	superblock.on_errors = CONTINUE_AFTER_ERRORS;
	superblock.checked = identity.now;
	superblock.revision = 1;
	superblock.first_inode = LOST_AND_FOUND_INODE;
	superblock.inode_size = INODE_SIZE;
	superblock.compatible = compatible::JOURNAL | HAS_ATTRIBUTES | compatible::HASHED_DIRECTORIES;
	superblock.incompatible = incompatible::FILE_TYPE | incompatible::EXTENTS | incompatible::WIDE;
	superblock.read_only_compatible = read_only::SPARSE_SUPERBLOCKS | read_only::LARGE_FILES | read_only::HUGE_FILES
		| read_only::MANY_SUBDIRECTORIES | read_only::EXTRA_INODE_SIZE | read_only::METADATA_CHECKSUMS;
	std::ranges::copy(identity.uuid, superblock.uuid);
	std::ranges::copy(identity.label.substr(0, MOST_LABEL), superblock.label);
	superblock.journal_inode = JOURNAL_INODE;
	std::memcpy(superblock.hash_seed, identity.hash_seed.data(), sizeof(superblock.hash_seed));
	superblock.hash_version = HALF_MD4;
	superblock.descriptor_size = sizeof(ext4::GroupDescriptor);
	superblock.mount_options = WITH_ATTRIBUTES;
	superblock.made = identity.now;
	superblock.least_extra_size = EXTRA_SIZE;
	superblock.wanted_extra_size = EXTRA_SIZE;
	superblock.flags = SIGNED_HASH;
	superblock.checksum_kind = CRC32C;
	return superblock;
}

// Inode number, its contents one run of blocks from start on
void put_inode(const std::span<Block> table, const std::uint32_t seed, const std::uint32_t number, const std::uint16_t mode,
	const std::uint16_t links, const std::uint32_t start, const std::uint32_t blocks, const std::uint32_t now)
{
	ext4::Inode inode{};
	inode.mode = mode;
	inode.links = links;
	inode.set_size(std::uint64_t{blocks} * BLOCK_SIZE);
	inode.blocks_low = blocks * SECTORS_PER_BLOCK;
	inode.accessed = inode.changed = inode.modified = inode.created = now;
	inode.flags = ext4::HAS_EXTENTS;
	inode.extra_size = EXTRA_SIZE;
	const std::span content{inode.content};
	constexpr std::uint16_t CAPACITY = (ext4::CONTENT_SIZE - sizeof(ext4::ExtentHeader)) / sizeof(ext4::Extent);
	ext4::put_record(std::as_writable_bytes(content), ext4::ExtentHeader{ext4::EXTENT_MAGIC, 1, CAPACITY, 0, 0});
	ext4::put_record(std::as_writable_bytes(content.subspan(sizeof(ext4::ExtentHeader))),
		ext4::Extent{0, static_cast<std::uint16_t>(blocks), 0, start});
	const std::size_t at = std::size_t{number - 1} * INODE_SIZE;
	const auto record = std::span{table[at / BLOCK_SIZE]}.subspan(at % BLOCK_SIZE, INODE_SIZE);
	ext4::put_record(record, inode);
	ext4::checksums::seal_inode(seed, number, record);
}

struct Entry {
	std::uint32_t inode;
	std::string_view name;
};

// A directory's block; without entries one that is unused
void put_entries(Block &block, const std::uint32_t inode_seed, const std::span<const Entry> entries)
{
	constexpr std::uint32_t END = BLOCK_SIZE - sizeof(ext4::DirectoryTail);
	constexpr std::uint8_t DIRECTORY = 2;
	std::uint32_t at = 0;
	for (std::size_t i = 0; i < entries.size(); ++i) {
		const auto &entry = entries[i];
		const auto needed = static_cast<std::uint32_t>((sizeof(ext4::DirectoryRecord) + entry.name.size() + 3) / 4 * 4);
		const auto length = i + 1 == entries.size() ? END - at : needed;
		ext4::put_record(record_at<ext4::DirectoryRecord>(block, at), ext4::DirectoryRecord{entry.inode,
			static_cast<std::uint16_t>(length), static_cast<std::uint8_t>(entry.name.size()), DIRECTORY});
		std::memcpy(block.data() + at + sizeof(ext4::DirectoryRecord), entry.name.data(), entry.name.size());
		at += length;
	}
	if (entries.empty()) {
		ext4::put_record(record_at<ext4::DirectoryRecord>(block, 0), ext4::DirectoryRecord{0, END, 0, 0});
	}
	ext4::checksums::seal_directory_block(inode_seed, block);
}

bool write_files(const Layout &layout, const Identity &identity, const std::uint32_t seed, Output &output)
{
	constexpr std::uint16_t DIRECTORY = 0040000;
	constexpr std::uint16_t REGULAR = 0100000;
	const auto directories_at = first_directory_block(layout);
	const auto journal_at = first_journal_block(layout);
	const auto table_at = group_of(layout, 0).inode_table;
	std::vector<Block> table(divided_up(LOST_AND_FOUND_INODE * INODE_SIZE, BLOCK_SIZE));
	put_inode(table, seed, ext4::ROOT_INODE, DIRECTORY | 0755, 3, directories_at, 1, identity.now);
	put_inode(table, seed, JOURNAL_INODE, REGULAR | 0600, 1, journal_at, layout.journal_blocks, identity.now);
	put_inode(table, seed, LOST_AND_FOUND_INODE, DIRECTORY | 0700, 2, directories_at + 1, LOST_AND_FOUND_BLOCKS, identity.now);

	std::vector<Block> directories(DIRECTORY_BLOCKS);
	const Entry root[] = {{ext4::ROOT_INODE, "."}, {ext4::ROOT_INODE, ".."}, {LOST_AND_FOUND_INODE, "lost+found"}};
	const Entry lost_and_found[] = {{LOST_AND_FOUND_INODE, "."}, {ext4::ROOT_INODE, ".."}};
	put_entries(directories[0], ext4::checksums::inode_seed(seed, ext4::ROOT_INODE, 0), root);
	const auto lost_and_found_seed = ext4::checksums::inode_seed(seed, LOST_AND_FOUND_INODE, 0);
	put_entries(directories[1], lost_and_found_seed, lost_and_found);
	for (std::uint32_t i = 2; i < DIRECTORY_BLOCKS; ++i) {
		put_entries(directories[i], lost_and_found_seed, {});
	}

	Block journal{};
	ext4::detail::JournalSuperblock superblock{};
	superblock.header = {ext4::detail::JOURNAL_MAGIC, static_cast<std::uint32_t>(ext4::detail::JournalBlock::SUPERBLOCK), 0u};
	superblock.block_size = BLOCK_SIZE;
	superblock.blocks = layout.journal_blocks;
	superblock.first = 1u;
	superblock.sequence = 1u;
	superblock.users = 1u;
	std::ranges::copy(identity.uuid, superblock.uuid);
	ext4::put_record(std::span{journal}, superblock);

	return output.clear(table_at, TABLE_BLOCKS) && output.write(table_at, std::as_bytes(std::span{table}))
		&& output.write(directories_at, std::as_bytes(std::span{directories}))
		&& output.clear(journal_at, layout.journal_blocks) && output.write(journal_at, journal);
}

// A group's bitmaps written, its descriptor returned
bool write_group(const Layout &layout, const std::uint32_t number, const std::uint32_t seed, Output &output,
	ext4::GroupDescriptor &descriptor)
{
	const auto group = group_of(layout, number);
	const std::uint32_t used_inodes = number == 0 ? LOST_AND_FOUND_INODE : 0;
	std::array<Block, 2> bitmaps{};
	set_bits(bitmaps[0], 0, group.used);
	set_bits(bitmaps[0], group.blocks, BLOCKS_PER_GROUP);	// past the volume's end: as if used
	set_bits(bitmaps[1], 0, used_inodes);
	set_bits(bitmaps[1], INODES_PER_GROUP, BLOCK_SIZE * 8);
	descriptor = {};
	descriptor.block_bitmap_low = group.block_bitmap;
	descriptor.inode_bitmap_low = group.inode_bitmap;
	descriptor.inode_table_low = group.inode_table;
	descriptor.set_free_blocks(group.blocks - group.used);
	descriptor.set_free_inodes(INODES_PER_GROUP - used_inodes);
	descriptor.set_unused_inodes(INODES_PER_GROUP - used_inodes);
	descriptor.set_directories(number == 0 ? 2 : 0);
	descriptor.flags = number == 0 ? ext4::INODE_TABLE_CLEARED : std::uint16_t{0};
	descriptor.set_block_bitmap_checksum(ext4::checksums::of_bitmap(seed, bitmaps[0]));
	descriptor.set_inode_bitmap_checksum(ext4::checksums::of_bitmap(seed, std::span{bitmaps[1]}.first(INODES_PER_GROUP / 8)));
	ext4::checksums::seal_group(seed, number, std::as_writable_bytes(std::span{&descriptor, 1}));
	return output.write(group.block_bitmap, std::as_bytes(std::span{bitmaps}));
}

// The superblock and the descriptors at a group's start
bool write_superblock(const std::uint32_t number, ext4::Superblock superblock, const std::span<const ext4::GroupDescriptor> descriptors,
	Output &output)
{
	superblock.group = static_cast<std::uint16_t>(number);
	ext4::checksums::seal_superblock(std::as_writable_bytes(std::span{&superblock, 1}));
	Block block{};
	const std::size_t at = number == 0 ? ext4::SUPERBLOCK_OFFSET : 0;
	ext4::put_record(record_at<ext4::Superblock>(block, at), superblock);
	const auto start = number * BLOCKS_PER_GROUP;
	return output.write(start + 1, std::as_bytes(descriptors)) && output.write(start, block);
}

} // namespace mkfs::ext4_format::detail

namespace mkfs::ext4_format {

std::optional<Layout> plan(const std::uint64_t sectors, Refusal &refusal)
{
	refusal = Refusal::NONE;
	if (sectors > std::numeric_limits<std::uint32_t>::max()) {
		refusal = Refusal::TOO_BIG;
		return std::nullopt;
	}
	Layout layout{};
	layout.blocks = static_cast<std::uint32_t>(sectors / SECTORS_PER_BLOCK);
	if (layout.blocks < detail::LEAST_BLOCKS) {
		refusal = Refusal::TOO_SMALL;
		return std::nullopt;
	}
	layout.journal_blocks = layout.blocks < 32768 ? 1024 : layout.blocks < 262144 ? 4096 : 16384;
	layout.groups = detail::divided_up(layout.blocks, detail::BLOCKS_PER_GROUP);
	layout.descriptor_blocks = detail::divided_up(layout.groups, detail::DESCRIPTORS_PER_BLOCK);
	const auto last = detail::group_of(layout, layout.groups - 1);
	if (last.blocks < last.used + detail::LEAST_ROOM) {	// (never the only group: LEAST_BLOCKS)
		--layout.groups;
		layout.blocks = layout.groups * detail::BLOCKS_PER_GROUP;
		layout.descriptor_blocks = detail::divided_up(layout.groups, detail::DESCRIPTORS_PER_BLOCK);
	}
	return layout;
}

bool make(const Layout &layout, const Identity &identity, Output &output)
{
	auto superblock = detail::superblock_of(layout, identity, 0);
	const auto seed = fs::ext4::checksums::volume_seed(superblock);
	std::vector<fs::ext4::GroupDescriptor> descriptors(std::size_t{layout.descriptor_blocks} * detail::DESCRIPTORS_PER_BLOCK);
	if (!output.clear(0, 1) || !detail::write_files(layout, identity, seed, output)) {
		return false;
	}
	for (std::uint32_t number = 0; number < layout.groups; ++number) {
		if (!detail::write_group(layout, number, seed, output, descriptors[number])) {
			return false;
		}
		superblock.free_blocks_low += descriptors[number].free_blocks();
	}
	for (auto number = layout.groups; number-- > 0;) {	// the volume's own last
		if (detail::has_superblock(number) && !detail::write_superblock(number, superblock, descriptors, output)) {
			return false;
		}
	}
	return true;
}

} // namespace mkfs::ext4_format
