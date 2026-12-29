// ext4's metadata checksums (ext4_checksums.h)
#include "ext4/ext4_checksums.h"

#include "ext4/ext4_structures.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace fs::ext4::checksums::detail {

constexpr std::uint32_t POLYNOMIAL = 0x82F63B78;	// 0x1EDC6F41 reflected
constexpr std::uint32_t START = 0xFFFFFFFF;

constexpr std::array<std::uint32_t, 256> make_table()
{
	std::array<std::uint32_t, 256> table{};
	for (std::uint32_t byte = 0; byte < 256; ++byte) {
		std::uint32_t crc = byte;
		for (int bit = 0; bit < 8; ++bit) {
			crc = (crc & 1) != 0 ? (crc >> 1) ^ POLYNOMIAL : crc >> 1;
		}
		table[byte] = crc;
	}
	return table;
}

constexpr auto TABLE = make_table();

template <typename T>
std::uint32_t with(const std::uint32_t crc, const T &value)
{
	return crc32c(crc, std::as_bytes(std::span{&value, 1}));
}

// data with size bytes at gap read as zeros
std::uint32_t with_gap(const std::uint32_t crc, const std::span<const std::byte> data, const std::size_t gap,
	const std::size_t size)
{
	constexpr std::array<std::byte, 4> ZEROS{};
	return crc32c(crc32c(crc32c(crc, data.first(gap)), std::span{ZEROS}.first(size)), data.subspan(gap + size));
}

// Where a hash index block's tail is; 0: it can't be right
std::size_t hash_tail_of(const std::span<const std::byte> block, const std::uint32_t start)
{
	const auto limits = record_of<HashLimits>(block.subspan(start));
	const std::size_t tail_at = start + std::size_t{limits.limit} * HASH_ENTRY_SIZE;
	return limits.count > limits.limit || tail_at + sizeof(HashTail) > block.size() ? 0 : tail_at;
}

std::uint32_t of_hash_block(const std::uint32_t inode_seed, const std::span<const std::byte> block, const std::uint32_t start,
	const std::size_t tail_at)
{
	const auto limits = record_of<HashLimits>(block.subspan(start));
	auto crc = crc32c(inode_seed, block.first(start + std::size_t{limits.count} * HASH_ENTRY_SIZE));
	crc = with(crc, record_of<HashTail>(block.subspan(tail_at)).reserved);
	return with(crc, std::uint32_t{0});
}

bool is_good_hash_block(const std::uint32_t inode_seed, const std::span<const std::byte> block, const std::uint32_t start)
{
	const auto tail_at = hash_tail_of(block, start);
	return tail_at != 0
		&& of_hash_block(inode_seed, block, start, tail_at) == record_of<HashTail>(block.subspan(tail_at)).checksum;
}

constexpr std::size_t CHECKSUM_LOW = offsetof(Inode, checksum_low);
constexpr std::size_t CHECKSUM_HIGH = offsetof(Inode, checksum_high);

// Whether the inode has room for the checksum's upper half
bool has_wide_checksum(const std::span<const std::byte> record)
{
	return record.size() > INODE_BASE && record_of<Inode>(record).has_up_to(CHECKSUM_HIGH + sizeof(Inode::checksum_high));
}

std::uint32_t of_inode(const std::uint32_t volume_seed, const std::uint32_t number, const std::span<const std::byte> record)
{
	const auto seed = inode_seed(volume_seed, number, record_of<Inode>(record).generation);
	if (!has_wide_checksum(record)) {
		return with_gap(seed, record, CHECKSUM_LOW, sizeof(Inode::checksum_low)) & 0xFFFF;
	}
	const auto front = with_gap(seed, record.first(CHECKSUM_HIGH), CHECKSUM_LOW, sizeof(Inode::checksum_low));
	return with_gap(front, record.subspan(CHECKSUM_HIGH), 0, sizeof(Inode::checksum_high));
}

} // namespace fs::ext4::checksums::detail

namespace fs::ext4::checksums {

std::uint32_t crc32c(std::uint32_t crc, const std::span<const std::byte> data)
{
	for (const auto byte : data) {
		crc = detail::TABLE[(crc ^ static_cast<std::uint8_t>(byte)) & 0xFF] ^ (crc >> 8);
	}
	return crc;
}

std::uint32_t volume_seed(const Superblock &superblock)
{
	return (superblock.incompatible & incompatible::CHECKSUM_SEED) != 0 ? superblock.checksum_seed
		: detail::with(detail::START, superblock.uuid);
}

std::uint32_t inode_seed(const std::uint32_t volume_seed, const std::uint32_t number, const std::uint32_t generation)
{
	return detail::with(detail::with(volume_seed, number), generation);
}

std::uint32_t of_superblock(const std::span<const std::byte> record)
{
	return crc32c(detail::START, record.first(offsetof(Superblock, checksum)));
}

std::uint16_t of_group(const std::uint32_t volume_seed, const std::uint32_t group, const std::span<const std::byte> record)
{
	return static_cast<std::uint16_t>(detail::with_gap(detail::with(volume_seed, group), record,
		offsetof(GroupDescriptor, checksum), sizeof(GroupDescriptor::checksum)));
}

bool is_good_inode(const std::uint32_t volume_seed, const std::uint32_t number, const std::span<const std::byte> record)
{
	const auto inode = record_of<Inode>(record);
	const std::uint32_t high = detail::has_wide_checksum(record) ? inode.checksum_high : 0;
	return detail::of_inode(volume_seed, number, record) == (high << 16 | inode.checksum_low);
}

bool is_good_extent_block(const std::uint32_t inode_seed, const std::span<const std::byte> block)
{
	const auto header = record_of<ExtentHeader>(block);
	const std::size_t end = sizeof(ExtentHeader) + std::size_t{header.capacity} * sizeof(Extent);
	return end + sizeof(std::uint32_t) <= block.size()
		&& crc32c(inode_seed, block.first(end)) == record_of<std::uint32_t>(block.subspan(end));
}

bool is_good_directory_block(const std::uint32_t inode_seed, const std::span<const std::byte> block, const bool is_hashed,
	const bool is_first)
{
	const auto body = block.first(block.size() - sizeof(DirectoryTail));
	const auto tail = record_of<DirectoryTail>(block.subspan(body.size()));
	if (is_hashed && is_first) {
		return detail::is_good_hash_block(inode_seed, block, HASH_ROOT_START);
	}
	if (tail.record.inode == 0 && tail.record.record_length == sizeof(DirectoryTail) && tail.record.name_length == 0
		&& tail.record.kind == TAIL_KIND) {
		return crc32c(inode_seed, body) == tail.checksum;
	}
	return is_hashed && detail::is_good_hash_block(inode_seed, block, HASH_NODE_START);
}

std::uint32_t of_bitmap(const std::uint32_t volume_seed, const std::span<const std::byte> bitmap)
{
	return crc32c(volume_seed, bitmap);
}

std::uint32_t of_attributes(const std::uint32_t volume_seed, const std::uint64_t number, const std::span<const std::byte> block)
{
	return detail::with_gap(detail::with(volume_seed, number), block, offsetof(AttributesHeader, checksum),
		sizeof(AttributesHeader::checksum));
}

void seal_superblock(const std::span<std::byte> record)
{
	put_record(record.subspan(offsetof(Superblock, checksum)), of_superblock(record));
}

void seal_group(const std::uint32_t volume_seed, const std::uint32_t group, const std::span<std::byte> record)
{
	put_record(record.subspan(offsetof(GroupDescriptor, checksum)), of_group(volume_seed, group, record));
}

void seal_inode(const std::uint32_t volume_seed, const std::uint32_t number, const std::span<std::byte> record)
{
	const auto checksum = detail::of_inode(volume_seed, number, record);
	put_record(record.subspan(detail::CHECKSUM_LOW), static_cast<std::uint16_t>(checksum));
	if (detail::has_wide_checksum(record)) {
		put_record(record.subspan(detail::CHECKSUM_HIGH), static_cast<std::uint16_t>(checksum >> 16));
	}
}

void seal_extent_block(const std::uint32_t inode_seed, const std::span<std::byte> block)
{
	const std::size_t end = sizeof(ExtentHeader) + std::size_t{record_of<ExtentHeader>(block).capacity} * sizeof(Extent);
	put_record(block.subspan(end), crc32c(inode_seed, block.first(end)));
}

void seal_directory_block(const std::uint32_t inode_seed, const std::span<std::byte> block)
{
	const auto body = block.first(block.size() - sizeof(DirectoryTail));
	put_record(block.subspan(body.size()),
		DirectoryTail{DirectoryRecord{0, sizeof(DirectoryTail), 0, TAIL_KIND}, crc32c(inode_seed, body)});
}

void seal_hash_block(const std::uint32_t inode_seed, const std::span<std::byte> block, const std::uint32_t start)
{
	const auto tail_at = detail::hash_tail_of(block, start);
	put_record(block.subspan(tail_at),
		HashTail{record_of<HashTail>(block.subspan(tail_at)).reserved, detail::of_hash_block(inode_seed, block, start, tail_at)});
}

} // namespace fs::ext4::checksums
