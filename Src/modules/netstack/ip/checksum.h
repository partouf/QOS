#pragma once

// The Internet checksum (RFC 1071), used by IPv4's header, UDP and TCP: the
// one's complement of the one's complement sum of the data as 16-bit
// big-endian words (an odd last byte padded with a zero). Data checked with
// its checksum in place sums to 0xFFFF, so its checksum comes out 0.
//
//   netstack::Checksum sum;
//   sum.add(header);
//   const std::uint16_t value = sum.result();
//
// The data may come in pieces of any length: an odd byte at the end of one
// piece is carried over to pair with the first byte of the next (a payload
// copied from a ring that wraps at an odd offset sums as if it were whole).

#include <cstddef>
#include <cstdint>
#include <span>

namespace netstack {

class Checksum {
public:
	// The bytes as the next part of the data
	void add(std::span<const std::byte> bytes);
	void add16(std::uint16_t word);	// as two bytes, most significant first
	void add32(std::uint32_t value);	// as four bytes

	// The data other summed, as the next part (what was added here so far
	// must have an even length, as a header in front of a payload has)
	void add(const Checksum &other);

	// Copy from into to (the same size) and add the bytes, in one pass
	void add_copied(std::span<std::byte> to, std::span<const std::byte> from);

	// The checksum of everything added so far (an odd last byte padded)
	[[nodiscard]] std::uint16_t result() const;

private:
	void add_word(std::uint32_t word);

	std::uint32_t sum_ = 0;		// the carries are folded back in at the end
	std::uint32_t odd_byte_ = 0;	// valid with has_odd_byte_: the high half of the next word
	bool has_odd_byte_ = false;
};

} // namespace netstack
