#pragma once
// CRC-32 as GPT (and zlib, Ethernet, PNG) uses it: polynomial 0x04C11DB7
// reflected (0xEDB88320), starting at all ones, the result inverted. Fed
// in pieces, so a GPT entry array can be checked a sector at a time:
//
//   std::uint32_t crc = crc32::START;
//   crc = crc32::update(crc, part1, size1);
//   crc = crc32::update(crc, part2, size2);
//   const auto result = crc32::finish(crc);	// "123456789": 0xCBF43926

#include <cstddef>
#include <cstdint>

namespace qos::storage::crc32 {

constexpr std::uint32_t START = 0xFFFFFFFF;

std::uint32_t update(std::uint32_t crc, const std::uint8_t *data, std::size_t size);

constexpr std::uint32_t finish(const std::uint32_t crc)
{
	return ~crc;
}

} // namespace qos::storage::crc32
