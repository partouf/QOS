#include "mbr_sector.h"

#include <algorithm>
#include <cstddef>

namespace installer::mbr_sector::detail {

constexpr std::size_t SIGNATURE_AT = 440;
constexpr std::size_t TABLE_AT = 446;
constexpr std::size_t ENTRY_SIZE = 16;
constexpr std::size_t MARK_AT = 510;
static_assert(TABLE_AT + MOST_ENTRIES * ENTRY_SIZE == MARK_AT);

void put_32(const std::span<char, SIZE> sector, const std::size_t at, const std::uint32_t value)
{
	for (std::size_t i = 0; i < 4; ++i) {
		sector[at + i] = static_cast<char>(value >> (8 * i));
	}
}

} // namespace installer::mbr_sector::detail

namespace installer::mbr_sector {

void put_table(const std::span<char, SIZE> sector, const std::uint32_t signature, const std::span<const Entry> entries)
{
	std::fill(sector.begin() + detail::SIGNATURE_AT, sector.end(), '\0');
	detail::put_32(sector, detail::SIGNATURE_AT, signature);
	for (std::size_t i = 0; i < std::min<std::size_t>(entries.size(), MOST_ENTRIES); ++i) {
		const auto at = detail::TABLE_AT + i * detail::ENTRY_SIZE;
		// (cylinders, heads and sectors: past what they reach, so LBA only)
		detail::put_32(sector, at, 0xFFFFFE00u | (entries[i].is_active ? 0x80u : 0u));
		detail::put_32(sector, at + 4, 0xFFFFFE00u | entries[i].type);
		detail::put_32(sector, at + 8, entries[i].first_sector);
		detail::put_32(sector, at + 12, entries[i].sectors);
	}
	sector[detail::MARK_AT] = static_cast<char>(0x55);
	sector[detail::MARK_AT + 1] = static_cast<char>(0xAA);
}

std::uint32_t signature_of(const std::span<const char, SIZE> sector)
{
	std::uint32_t value = 0;
	for (std::size_t i = 0; i < 4; ++i) {
		value |= std::uint32_t{static_cast<std::uint8_t>(sector[detail::SIGNATURE_AT + i])} << (8 * i);
	}
	return value;
}

bool is_boot_sector(const std::span<const char, SIZE> sector)
{
	return static_cast<std::uint8_t>(sector[detail::MARK_AT]) == 0x55 && static_cast<std::uint8_t>(sector[detail::MARK_AT + 1]) == 0xAA;
}

} // namespace installer::mbr_sector
