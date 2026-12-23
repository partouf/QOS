#pragma once

// SHA-256 (FIPS 180-4), for what checks a package's files against its
// signed manifest without OpenSSL: sbin/update (Docs/Packages.md). Only
// standard headers, nothing that allocates (Src/cpp/signing/sha256.cpp).

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace qos::sha256 {

constexpr std::size_t DIGEST_BYTES = 32;
using Digest = std::array<std::uint8_t, DIGEST_BYTES>;

class Hasher {
public:
	void add(std::span<const std::uint8_t> bytes);
	// The digest of everything added; the hasher can't be used afterwards
	Digest finish();

private:
	void compress(const std::uint8_t *block);

	std::array<std::uint32_t, 8> state_{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
		0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
	std::array<std::uint8_t, 64> block_{};
	std::size_t filled_ = 0;
	std::uint64_t length_ = 0;	// bytes added
};

Digest of(std::span<const std::uint8_t> bytes);

// The digest in lowercase hex (64 characters) into text, which must have room for them
void to_hex(const Digest &digest, std::span<char, DIGEST_BYTES * 2> text);

} // namespace qos::sha256
