#pragma once
// ext4's metadata checksums (METADATA_CHECKSUMS, Docs/Ext4.md): CRC-32C
// without the final inversion. Each takes the raw record or block and
// leaves the stored checksum itself out.
#include <cstddef>
#include <cstdint>
#include <span>

namespace fs::ext4 {

struct Superblock;

namespace checksums {

std::uint32_t crc32c(std::uint32_t crc, std::span<const std::byte> data);

// What a volume's checksums start from
std::uint32_t volume_seed(const Superblock &superblock);
// What those of an inode's extent and directory blocks start from
std::uint32_t inode_seed(std::uint32_t volume_seed, std::uint32_t number, std::uint32_t generation);

std::uint32_t of_superblock(std::span<const std::byte> record);
std::uint16_t of_group(std::uint32_t volume_seed, std::uint32_t group, std::span<const std::byte> record);

// Whether the block's or record's own checksum is right; false too if the
// block has no room for one
bool is_good_inode(std::uint32_t volume_seed, std::uint32_t number, std::span<const std::byte> record);
bool is_good_extent_block(std::uint32_t inode_seed, std::span<const std::byte> block);
// A directory's block with entries, or one of its hash index (is_first: the
// directory's block 0)
bool is_good_directory_block(std::uint32_t inode_seed, std::span<const std::byte> block, bool is_hashed, bool is_first);

std::uint32_t of_bitmap(std::uint32_t volume_seed, std::span<const std::byte> bitmap);
std::uint32_t of_attributes(std::uint32_t volume_seed, std::uint64_t number, std::span<const std::byte> block);

// The checksum put into the record or block, in its place
void seal_superblock(std::span<std::byte> record);
void seal_group(std::uint32_t volume_seed, std::uint32_t group, std::span<std::byte> record);
void seal_inode(std::uint32_t volume_seed, std::uint32_t number, std::span<std::byte> record);
void seal_extent_block(std::uint32_t inode_seed, std::span<std::byte> block);
void seal_directory_block(std::uint32_t inode_seed, std::span<std::byte> block);	// one with entries; its tail too
void seal_hash_block(std::uint32_t inode_seed, std::span<std::byte> block, std::uint32_t start);	// HASH_..._START

} // namespace checksums

} // namespace fs::ext4
