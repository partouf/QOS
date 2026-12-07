#pragma once

// Fields in network byte order (big-endian: most significant byte first),
// as every protocol header has them, read from and written to bytes at
// any alignment. constexpr, so defined here.

#include <cstddef>
#include <cstdint>

namespace netstack {

constexpr std::uint16_t read16(const std::byte *bytes)
{
	return static_cast<std::uint16_t>(std::to_integer<std::uint16_t>(bytes[0]) << 8 | std::to_integer<std::uint16_t>(bytes[1]));
}

constexpr std::uint32_t read32(const std::byte *bytes)
{
	return std::uint32_t{read16(bytes)} << 16 | read16(bytes + 2);
}

constexpr void write16(std::byte *bytes, const std::uint16_t value)
{
	bytes[0] = static_cast<std::byte>(value >> 8);
	bytes[1] = static_cast<std::byte>(value);
}

constexpr void write32(std::byte *bytes, const std::uint32_t value)
{
	write16(bytes, static_cast<std::uint16_t>(value >> 16));
	write16(bytes + 2, static_cast<std::uint16_t>(value));
}

} // namespace netstack
