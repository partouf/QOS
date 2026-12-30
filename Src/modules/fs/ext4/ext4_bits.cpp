// ext4's bitmaps (ext4_bits.h)
#include "ext4/ext4_bits.h"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

namespace fs::ext4::bits::detail {

constexpr std::uint32_t WORD = 64;	// bits
constexpr std::uint64_t ALL = ~std::uint64_t{0};

std::span<const std::uint64_t> words_of(const std::span<const std::byte> bitmap)
{
	const auto count = bitmap.size() / sizeof(std::uint64_t);
	return {std::start_lifetime_as_array<std::uint64_t>(static_cast<const void *>(bitmap.data()), count), count};
}

std::span<std::uint64_t> words_of(const std::span<std::byte> bitmap)
{
	const auto count = bitmap.size() / sizeof(std::uint64_t);
	return {std::start_lifetime_as_array<std::uint64_t>(static_cast<void *>(bitmap.data()), count), count};
}

// (std::popcount needs libgcc, which a module hasn't)
std::uint32_t ones_in(std::uint64_t word)
{
	word -= word >> 1 & 0x5555555555555555;
	word = (word & 0x3333333333333333) + (word >> 2 & 0x3333333333333333);
	word = (word + (word >> 4)) & 0x0F0F0F0F0F0F0F0F;
	return static_cast<std::uint32_t>(word * 0x0101010101010101 >> 56);
}

// The first set bit of the bitmap with flipped's bits flipped in every word
std::uint32_t next(const std::span<const std::byte> bitmap, const std::uint32_t from, const std::uint32_t end,
	const std::uint64_t flipped)
{
	const auto words = words_of(bitmap);
	for (auto bit = from; bit < end; bit = (bit / WORD + 1) * WORD) {
		if (const auto rest = (words[bit / WORD] ^ flipped) >> bit % WORD; rest != 0) {
			return std::min(end, bit + static_cast<std::uint32_t>(std::countr_zero(rest)));
		}
	}
	return end;
}

template <typename Operation>
void for_each_mask(const std::uint32_t from, const std::uint32_t end, Operation operation)
{
	for (auto bit = from; bit < end;) {
		const auto count = std::min(WORD - bit % WORD, end - bit);
		operation(bit / WORD, ALL >> (WORD - count) << bit % WORD);
		bit += count;
	}
}

} // namespace fs::ext4::bits::detail

namespace fs::ext4::bits {

bool is_set(const std::span<const std::byte> bitmap, const std::uint32_t bit)
{
	return (bitmap[bit / 8] & std::byte{1} << bit % 8) != std::byte{};
}

void set(const std::span<std::byte> bitmap, const std::uint32_t from, const std::uint32_t end)
{
	const auto words = detail::words_of(bitmap);
	detail::for_each_mask(from, end, [&](const std::uint32_t word, const std::uint64_t mask) { words[word] |= mask; });
}

void clear(const std::span<std::byte> bitmap, const std::uint32_t from, const std::uint32_t end)
{
	const auto words = detail::words_of(bitmap);
	detail::for_each_mask(from, end, [&](const std::uint32_t word, const std::uint64_t mask) { words[word] &= ~mask; });
}

std::uint32_t next_set(const std::span<const std::byte> bitmap, const std::uint32_t from, const std::uint32_t end)
{
	return detail::next(bitmap, from, end, 0);
}

std::uint32_t next_clear(const std::span<const std::byte> bitmap, const std::uint32_t from, const std::uint32_t end)
{
	return detail::next(bitmap, from, end, detail::ALL);
}

std::uint32_t count_clear(const std::span<const std::byte> bitmap, const std::uint32_t end)
{
	const auto words = detail::words_of(bitmap);
	std::uint32_t clear = 0;
	detail::for_each_mask(0, end, [&](const std::uint32_t word, const std::uint64_t mask) { clear += detail::ones_in(~words[word] & mask); });
	return clear;
}

void add(const std::span<std::byte> bitmap, const std::span<const std::byte> added)
{
	const auto words = detail::words_of(bitmap);
	const auto more = detail::words_of(added);
	for (std::size_t i = 0; i < words.size(); ++i) {
		words[i] |= more[i];
	}
}

} // namespace fs::ext4::bits
