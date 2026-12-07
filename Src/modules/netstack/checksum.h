#pragma once

// The Internet checksum (RFC 1071), used by IPv4's header and by UDP: the
// one's complement of the one's complement sum of the data as 16-bit
// big-endian words (an odd last byte padded with a zero). Data checked with
// its checksum in place sums to 0xFFFF, so its checksum comes out 0.
//
//   netstack::Checksum sum;
//   sum.add(header);
//   const std::uint16_t value = sum.result();

#include <cstddef>
#include <cstdint>
#include <span>

namespace netstack {

class Checksum {
public:
	// The bytes as the next words; an odd count is padded with a zero, so
	// only the last piece may be odd
	void add(std::span<const std::byte> bytes);
	void add16(std::uint16_t word);
	void add32(std::uint32_t value);	// as two words

	// The checksum of everything added so far
	[[nodiscard]] std::uint16_t result() const;

private:
	std::uint32_t sum_ = 0;	// the carries are folded back in at the end
};

} // namespace netstack
