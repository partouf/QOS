#pragma once
// Sector 0 of a disk with an MBR (Src/boot.asm has its layout too). Pure
// (host-tested, tools/tests/installer_test.cpp).
#include <cstdint>
#include <span>

namespace installer::mbr_sector {

constexpr std::uint32_t SIZE = 512;
constexpr std::uint32_t MOST_ENTRIES = 4;

struct Entry {
	std::uint8_t type;
	bool is_active;
	std::uint32_t first_sector;
	std::uint32_t sectors;
};

// The disk signature, these entries (the others empty) and the mark at the
// end; the boot code before them stays
void put_table(std::span<char, SIZE> sector, std::uint32_t signature, std::span<const Entry> entries);

std::uint32_t signature_of(std::span<const char, SIZE> sector);
bool is_boot_sector(std::span<const char, SIZE> sector);

} // namespace installer::mbr_sector
