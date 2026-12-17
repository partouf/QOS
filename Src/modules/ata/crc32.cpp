// CRC-32 (see crc32.h), a byte at a time through a table made at compile time
#include "crc32.h"

#include <array>

namespace qos::storage::crc32::detail {

constexpr std::uint32_t POLYNOMIAL = 0xEDB88320;	// 0x04C11DB7 reflected

constexpr std::array<std::uint32_t, 256> make_table()
{
	std::array<std::uint32_t, 256> table{};
	for (std::uint32_t byte = 0; byte < 256; ++byte) {
		std::uint32_t crc = byte;
		for (int bit = 0; bit < 8; ++bit) {
			crc = (crc & 1) != 0 ? (crc >> 1) ^ POLYNOMIAL : crc >> 1;
		}
		table[byte] = crc;
	}
	return table;
}

constexpr auto TABLE = make_table();

} // namespace qos::storage::crc32::detail

namespace qos::storage::crc32 {

std::uint32_t update(std::uint32_t crc, const std::uint8_t *data, const std::size_t size)
{
	for (std::size_t i = 0; i < size; ++i) {
		crc = detail::TABLE[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
	}
	return crc;
}

std::uint32_t finish(const std::uint32_t crc)
{
	return ~crc;
}

} // namespace qos::storage::crc32
