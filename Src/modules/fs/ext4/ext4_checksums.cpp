// ext4's metadata checksums (ext4_checksums.h)
#include "ext4/ext4_checksums.h"

#include "ext4/ext4_structures.h"
#include "qos/cpuid.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace fs::ext4::checksums::detail {

constexpr std::uint32_t POLYNOMIAL = 0x82F63B78;	// 0x1EDC6F41 reflected
constexpr std::uint32_t START = 0xFFFFFFFF;

constexpr std::size_t WORD = sizeof(std::uint64_t);

// TABLES[n][byte]: byte's, with n bytes of zeros after it
using Tables = std::array<std::array<std::uint32_t, 256>, WORD>;

constexpr Tables make_tables()
{
	Tables tables{};
	for (std::uint32_t byte = 0; byte < 256; ++byte) {
		std::uint32_t crc = byte;
		for (int bit = 0; bit < 8; ++bit) {
			crc = (crc & 1) != 0 ? (crc >> 1) ^ POLYNOMIAL : crc >> 1;
		}
		tables[0][byte] = crc;
	}
	for (std::size_t after = 1; after < WORD; ++after) {
		for (std::size_t byte = 0; byte < 256; ++byte) {
			const auto before = tables[after - 1][byte];
			tables[after][byte] = tables[0][before & 0xFF] ^ (before >> 8);
		}
	}
	return tables;
}

constexpr auto TABLES = make_tables();

std::uint64_t word_at(const std::byte *const bytes)
{
	std::uint64_t word;
	__builtin_memcpy(&word, bytes, sizeof(word));	// (std::memcpy is a call here: -fno-builtin)
	return word;
}

std::uint32_t crc32c_by_tables(std::uint32_t crc, std::span<const std::byte> data)
{
	for (; data.size() >= WORD; data = data.subspan(WORD)) {
		const auto word = word_at(data.data()) ^ crc;
		crc = 0;
		for (std::size_t i = 0; i < WORD; ++i) {
			crc ^= TABLES[WORD - 1 - i][word >> (8 * i) & 0xFF];
		}
	}
	for (const auto byte : data) {
		crc = TABLES[0][(crc ^ static_cast<std::uint8_t>(byte)) & 0xFF] ^ (crc >> 8);
	}
	return crc;
}

// With the processor's instruction for it (SSE4.2's, but it uses none of SSE's registers)
[[gnu::target("crc32")]] std::uint32_t crc32c_by_instruction(std::uint32_t crc, std::span<const std::byte> data)
{
#if defined(__x86_64__)
	for (; data.size() >= WORD; data = data.subspan(WORD)) {
		crc = static_cast<std::uint32_t>(__builtin_ia32_crc32di(crc, word_at(data.data())));
	}
#endif
	for (const auto byte : data) {
		crc = __builtin_ia32_crc32qi(crc, static_cast<std::uint8_t>(byte));
	}
	return crc;
}

const bool HAS_INSTRUCTION = qos::cpuid::detect().has_ecx(qos::cpuid::ECX_SSE42);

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
	const auto &limits = *view_of<HashLimits>(block.subspan(start));
	const std::size_t tail_at = start + std::size_t{limits.limit} * HASH_ENTRY_SIZE;
	return limits.count > limits.limit || tail_at + sizeof(HashTail) > block.size() ? 0 : tail_at;
}

std::uint32_t of_hash_block(const std::uint32_t inode_seed, const std::span<const std::byte> block, const std::uint32_t start,
	const std::size_t tail_at)
{
	const auto &limits = *view_of<HashLimits>(block.subspan(start));
	auto crc = crc32c(inode_seed, block.first(start + std::size_t{limits.count} * HASH_ENTRY_SIZE));
	crc = with(crc, view_of<HashTail>(block.subspan(tail_at))->reserved);
	return with(crc, std::uint32_t{0});
}

bool is_good_hash_block(const std::uint32_t inode_seed, const std::span<const std::byte> block, const std::uint32_t start)
{
	const auto tail_at = hash_tail_of(block, start);
	return tail_at != 0
		&& of_hash_block(inode_seed, block, start, tail_at) == view_of<HashTail>(block.subspan(tail_at))->checksum;
}

constexpr std::size_t CHECKSUM_LOW = offsetof(Inode, checksum_low);
constexpr std::size_t CHECKSUM_HIGH = offsetof(Inode, checksum_high);

// A field of an inode's record, which can be shorter than Inode
template <typename Field>
const Field &field_of(const std::span<const std::byte> record, const std::size_t at)
{
	return *view_of<Field>(record.subspan(at));
}

// Whether the inode has room for the checksum's upper half
bool has_wide_checksum(const std::span<const std::byte> record)
{
	return record.size() > INODE_BASE && INODE_BASE + field_of<std::uint16_t>(record, offsetof(Inode, extra_size))
		>= CHECKSUM_HIGH + sizeof(Inode::checksum_high);
}

std::uint32_t of_inode(const std::uint32_t volume_seed, const std::uint32_t number, const std::span<const std::byte> record)
{
	const auto seed = inode_seed(volume_seed, number, field_of<std::uint32_t>(record, offsetof(Inode, generation)));
	if (!has_wide_checksum(record)) {
		return with_gap(seed, record, CHECKSUM_LOW, sizeof(Inode::checksum_low)) & 0xFFFF;
	}
	const auto front = with_gap(seed, record.first(CHECKSUM_HIGH), CHECKSUM_LOW, sizeof(Inode::checksum_low));
	return with_gap(front, record.subspan(CHECKSUM_HIGH), 0, sizeof(Inode::checksum_high));
}

} // namespace fs::ext4::checksums::detail

namespace fs::ext4::checksums {

std::uint32_t crc32c(const std::uint32_t crc, const std::span<const std::byte> data)
{
	return detail::HAS_INSTRUCTION ? detail::crc32c_by_instruction(crc, data) : detail::crc32c_by_tables(crc, data);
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
	const std::uint32_t low = detail::field_of<std::uint16_t>(record, detail::CHECKSUM_LOW);
	const std::uint32_t high = detail::has_wide_checksum(record) ? detail::field_of<std::uint16_t>(record, detail::CHECKSUM_HIGH) : 0;
	return detail::of_inode(volume_seed, number, record) == (high << 16 | low);
}

bool is_good_extent_block(const std::uint32_t inode_seed, const std::span<const std::byte> block)
{
	const std::size_t end = sizeof(ExtentHeader) + std::size_t{view_of<ExtentHeader>(block)->capacity} * sizeof(Extent);
	return end + sizeof(std::uint32_t) <= block.size()
		&& crc32c(inode_seed, block.first(end)) == *view_of<std::uint32_t>(block.subspan(end));
}

bool is_good_directory_block(const std::uint32_t inode_seed, const std::span<const std::byte> block, const bool is_hashed,
	const bool is_first)
{
	const auto body = block.first(block.size() - sizeof(DirectoryTail));
	const auto &tail = *view_of<DirectoryTail>(block.subspan(body.size()));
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
	const std::size_t end = sizeof(ExtentHeader) + std::size_t{view_of<ExtentHeader>(block)->capacity} * sizeof(Extent);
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
	view_of<HashTail>(block.subspan(tail_at))->checksum = detail::of_hash_block(inode_seed, block, start, tail_at);
}

} // namespace fs::ext4::checksums
