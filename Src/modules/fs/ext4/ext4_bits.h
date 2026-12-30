#pragma once
// ext4's bitmaps (free blocks and inodes), 64 bits at a time. A bitmap's
// size is a multiple of 8 bytes; bits go from from up to end.
#include <cstddef>
#include <cstdint>
#include <span>

namespace fs::ext4::bits {

bool is_set(std::span<const std::byte> bitmap, std::uint32_t bit);
void set(std::span<std::byte> bitmap, std::uint32_t from, std::uint32_t end);
void clear(std::span<std::byte> bitmap, std::uint32_t from, std::uint32_t end);

// The first such bit; end: there is none
std::uint32_t next_set(std::span<const std::byte> bitmap, std::uint32_t from, std::uint32_t end);
std::uint32_t next_clear(std::span<const std::byte> bitmap, std::uint32_t from, std::uint32_t end);

std::uint32_t count_clear(std::span<const std::byte> bitmap, std::uint32_t end);

// What is set in added set in bitmap too; both are the same size
void add(std::span<std::byte> bitmap, std::span<const std::byte> added);

} // namespace fs::ext4::bits
