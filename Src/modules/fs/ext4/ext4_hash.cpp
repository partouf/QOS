// The hash of a name in a hashed directory (ext4_hash.h), as Linux has them
// (fs/ext4/hash.c)
#include "ext4/ext4_hash.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace fs::ext4::detail {

using State = std::array<std::uint32_t, 4>;

std::uint32_t value_of(const char byte, const bool is_unsigned)
{
	return is_unsigned ? static_cast<std::uint32_t>(static_cast<unsigned char>(byte))
		: static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<signed char>(byte)));
}

// The first WORDS words of name, filled up with its length
template <std::size_t WORDS>
std::array<std::uint32_t, WORDS> words_of(const std::string_view name, const bool is_unsigned)
{
	const auto length = static_cast<std::uint32_t>(name.size());
	std::uint32_t pad = length | length << 8;
	pad |= pad << 16;
	std::array<std::uint32_t, WORDS> words;
	for (std::size_t word = 0; word < WORDS; ++word) {
		words[word] = pad;
		for (std::size_t at = word * 4; at < std::min(name.size(), word * 4 + 4); ++at) {
			words[word] = value_of(name[at], is_unsigned) + (words[word] << 8);
		}
	}
	return words;
}

template <typename Mix>
void half_md4_round(State &state, const std::array<std::uint32_t, 8> &words, Mix mix, const std::uint32_t constant,
	const std::array<int, 4> &shifts, const std::array<std::uint8_t, 8> &order)
{
	auto &[a, b, c, d] = state;
	for (std::size_t i = 0; i < order.size(); ++i) {
		const auto mixed = std::rotl(a + mix(b, c, d) + words[order[i]] + constant, shifts[i % 4]);
		a = d;
		d = c;
		c = b;
		b = mixed;
	}
}

void half_md4(State &state, const std::array<std::uint32_t, 8> &words)
{
	using Word = std::uint32_t;
	auto next = state;
	half_md4_round(next, words, [](const Word x, const Word y, const Word z) { return z ^ (x & (y ^ z)); }, 0,
		{3, 7, 11, 19}, {0, 1, 2, 3, 4, 5, 6, 7});
	half_md4_round(next, words, [](const Word x, const Word y, const Word z) { return (x & y) + ((x ^ y) & z); }, 0x5A827999,
		{3, 5, 9, 13}, {1, 3, 5, 7, 0, 2, 4, 6});
	half_md4_round(next, words, [](const Word x, const Word y, const Word z) { return x ^ y ^ z; }, 0x6ED9EBA1,
		{3, 9, 11, 15}, {3, 7, 2, 6, 1, 5, 0, 4});
	for (std::size_t i = 0; i < state.size(); ++i) {
		state[i] += next[i];
	}
}

void tea(State &state, const std::array<std::uint32_t, 4> &words)
{
	std::uint32_t sum = 0;
	auto first = state[0];
	auto second = state[1];
	for (int round = 0; round < 16; ++round) {
		sum += 0x9E3779B9;
		first += ((second << 4) + words[0]) ^ (second + sum) ^ ((second >> 5) + words[1]);
		second += ((first << 4) + words[2]) ^ (first + sum) ^ ((first >> 5) + words[3]);
	}
	state[0] += first;
	state[1] += second;
}

std::uint32_t legacy(const std::string_view name, const bool is_unsigned)
{
	std::uint32_t last = 0x12A3FE2D;
	std::uint32_t before = 0x37ABE8F9;
	for (const char byte : name) {
		auto hash = before + (last ^ (value_of(byte, is_unsigned) * 7152373));
		if ((hash & 0x80000000) != 0) {
			hash -= 0x7FFFFFFF;
		}
		before = last;
		last = hash;
	}
	return last << 1;
}

} // namespace fs::ext4::detail

namespace fs::ext4 {

std::uint32_t hash_of(std::string_view name, const HashVersion version, const bool is_unsigned,
	const std::array<std::uint32_t, 4> &seed)
{
	detail::State state{0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476};
	if (seed != std::array<std::uint32_t, 4>{}) {
		state = seed;
	}
	std::uint32_t hash = 0;
	switch (version) {
	case HashVersion::LEGACY:
		hash = detail::legacy(name, is_unsigned);
		break;
	case HashVersion::HALF_MD4:
		for (; !name.empty(); name.remove_prefix(std::min<std::size_t>(name.size(), 32))) {
			detail::half_md4(state, detail::words_of<8>(name, is_unsigned));
		}
		hash = state[1];
		break;
	case HashVersion::TEA:
		for (; !name.empty(); name.remove_prefix(std::min<std::size_t>(name.size(), 16))) {
			detail::tea(state, detail::words_of<4>(name, is_unsigned));
		}
		hash = state[0];
		break;
	}
	hash &= ~1u;
	constexpr std::uint32_t RESERVED = 0xFFFFFFFE;	// the end of a listing, on Linux
	return hash == RESERVED ? RESERVED - 2 : hash;
}

} // namespace fs::ext4
