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

bool is_good_hash_block(const std::uint32_t inode_seed, const std::span<const std::byte> block, const std::uint32_t start)
{
	const auto limits = record_of<HashLimits>(block.subspan(start));
	const std::size_t tail_at = start + std::size_t{limits.limit} * HASH_ENTRY_SIZE;
	if (limits.count > limits.limit || tail_at + sizeof(HashTail) > block.size()) {
		return false;
	}
	const auto tail = record_of<HashTail>(block.subspan(tail_at));
	auto crc = crc32c(inode_seed, block.first(start + std::size_t{limits.count} * HASH_ENTRY_SIZE));
	crc = with(crc, tail.reserved);
	return with(crc, std::uint32_t{0}) == tail.checksum;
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
	constexpr std::size_t LOW = offsetof(Inode, checksum_low);
	constexpr std::size_t HIGH = offsetof(Inode, checksum_high);
	const auto inode = record_of<Inode>(record);
	const auto seed = inode_seed(volume_seed, number, inode.generation);
	if (record.size() == INODE_BASE || !inode.has_up_to(HIGH + sizeof(inode.checksum_high))) {
		return static_cast<std::uint16_t>(detail::with_gap(seed, record, LOW, sizeof(inode.checksum_low))) == inode.checksum_low;
	}
	const auto front = detail::with_gap(seed, record.first(HIGH), LOW, sizeof(inode.checksum_low));
	return detail::with_gap(front, record.subspan(HIGH), 0, sizeof(inode.checksum_high))
		== (std::uint32_t{inode.checksum_high} << 16 | inode.checksum_low);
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

} // namespace fs::ext4::checksums
