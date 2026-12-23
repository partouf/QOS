// SHA-256 (see qos/sha256.h), written from FIPS 180-4
#include "qos/sha256.h"

#include <algorithm>
#include <bit>

namespace qos::sha256::detail {

constexpr std::array<std::uint32_t, 64> ROUND_CONSTANTS = {
	0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
	0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
	0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
	0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
	0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
	0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
	0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
	0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

constexpr std::size_t BLOCK_BYTES = 64;

std::uint32_t big_endian_word(const std::uint8_t *bytes)
{
	return (std::uint32_t{bytes[0]} << 24) | (std::uint32_t{bytes[1]} << 16) | (std::uint32_t{bytes[2]} << 8) | bytes[3];
}

} // namespace qos::sha256::detail

namespace qos::sha256 {

void Hasher::compress(const std::uint8_t *const block)
{
	std::array<std::uint32_t, 64> schedule;
	for (std::size_t i = 0; i < 16; ++i) {
		schedule[i] = detail::big_endian_word(block + i * 4);
	}
	for (std::size_t i = 16; i < 64; ++i) {
		const auto s0 = std::rotr(schedule[i - 15], 7) ^ std::rotr(schedule[i - 15], 18) ^ (schedule[i - 15] >> 3);
		const auto s1 = std::rotr(schedule[i - 2], 17) ^ std::rotr(schedule[i - 2], 19) ^ (schedule[i - 2] >> 10);
		schedule[i] = schedule[i - 16] + s0 + schedule[i - 7] + s1;
	}
	auto [a, b, c, d, e, f, g, h] = state_;
	for (std::size_t i = 0; i < 64; ++i) {
		const auto sum1 = std::rotr(e, 6) ^ std::rotr(e, 11) ^ std::rotr(e, 25);
		const auto choice = (e & f) ^ (~e & g);
		const auto first = h + sum1 + choice + detail::ROUND_CONSTANTS[i] + schedule[i];
		const auto sum0 = std::rotr(a, 2) ^ std::rotr(a, 13) ^ std::rotr(a, 22);
		const auto majority = (a & b) ^ (a & c) ^ (b & c);
		const auto second = sum0 + majority;
		h = g;
		g = f;
		f = e;
		e = d + first;
		d = c;
		c = b;
		b = a;
		a = first + second;
	}
	const std::array<std::uint32_t, 8> worked{a, b, c, d, e, f, g, h};
	for (std::size_t i = 0; i < 8; ++i) {
		state_[i] += worked[i];
	}
}

void Hasher::add(std::span<const std::uint8_t> bytes)
{
	length_ += bytes.size();
	while (!bytes.empty()) {
		if (filled_ == 0 && bytes.size() >= detail::BLOCK_BYTES) {
			compress(bytes.data());
			bytes = bytes.subspan(detail::BLOCK_BYTES);
			continue;
		}
		const auto taken = std::min(detail::BLOCK_BYTES - filled_, bytes.size());
		for (std::size_t i = 0; i < taken; ++i) {
			block_[filled_ + i] = bytes[i];
		}
		filled_ += taken;
		bytes = bytes.subspan(taken);
		if (filled_ == detail::BLOCK_BYTES) {
			compress(block_.data());
			filled_ = 0;
		}
	}
}

Digest Hasher::finish()
{
	const auto bits = length_ * 8;
	block_[filled_++] = 0x80;
	if (filled_ > detail::BLOCK_BYTES - 8) {
		while (filled_ < detail::BLOCK_BYTES) {
			block_[filled_++] = 0;
		}
		compress(block_.data());
		filled_ = 0;
	}
	while (filled_ < detail::BLOCK_BYTES - 8) {
		block_[filled_++] = 0;
	}
	for (std::size_t i = 0; i < 8; ++i) {
		block_[detail::BLOCK_BYTES - 1 - i] = static_cast<std::uint8_t>(bits >> (8 * i));
	}
	compress(block_.data());
	Digest digest;
	for (std::size_t i = 0; i < 8; ++i) {
		digest[i * 4] = static_cast<std::uint8_t>(state_[i] >> 24);
		digest[i * 4 + 1] = static_cast<std::uint8_t>(state_[i] >> 16);
		digest[i * 4 + 2] = static_cast<std::uint8_t>(state_[i] >> 8);
		digest[i * 4 + 3] = static_cast<std::uint8_t>(state_[i]);
	}
	return digest;
}

Digest of(const std::span<const std::uint8_t> bytes)
{
	Hasher hasher;
	hasher.add(bytes);
	return hasher.finish();
}

void to_hex(const Digest &digest, const std::span<char, DIGEST_BYTES * 2> text)
{
	constexpr char DIGITS[] = "0123456789abcdef";
	for (std::size_t i = 0; i < DIGEST_BYTES; ++i) {
		text[i * 2] = DIGITS[digest[i] >> 4];
		text[i * 2 + 1] = DIGITS[digest[i] & 0xF];
	}
}

} // namespace qos::sha256
