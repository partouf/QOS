#pragma once

// The interface of QKernel's module acpi (Src/cpp/kernel/modules/acpi_module.cpp,
// kernel side qos/kernel/acpi.h): the firmware's ACPI tables, for listing and for
// whoever decodes one (bin/lsacpi; later drivers such as an HPET module).
// Plain C++: it needs nothing from QOS. Open to programs and modules; read
// only, except restart() (privileged users).
//
// The tables are numbered 0, 1, ...: the RSDT first, then the tables it
// lists in its order, with the FACS and the DSDT (which the FADT, "FACP",
// points to) right after the FADT. Every table starts with a 36-byte
// header, except the FACS, which has only its signature and length.
//
//   acpi::Table table;
//   for (std::uint32_t index = 0; acpi::table(index, table); ++index) { ... }
//   const auto hpet = acpi::find("HPET");
//   char bytes[64];
//   acpi::read(hpet, 0, bytes);	// the table's first 64 bytes

#include <cstdint>
#include <span>
#include <string_view>

namespace acpi {

constexpr std::uint32_t NONE = 0xFFFFFFFF;

// Table::flags
constexpr std::uint8_t HAS_HEADER = 1u << 0;	// the 36-byte header (not the FACS)
constexpr std::uint8_t CHECKSUM_OK = 1u << 1;	// all its bytes add up to 0 (with a header)

struct Table {
	std::uint32_t index;
	std::uint32_t address;		// physical
	std::uint32_t length;		// bytes, the header included
	char signature[4];		// "APIC", "FACP", "DSDT", ...
	std::uint8_t revision;
	std::uint8_t flags;		// HAS_HEADER, CHECKSUM_OK
	char oem[6];			// from the header; spaces without one
	char oem_table[8];
	std::uint32_t oem_revision;
	char creator[4];
	std::uint32_t creator_revision;

	constexpr std::string_view signature_view() const { return {signature, sizeof(signature)}; }
	constexpr std::string_view oem_view() const { return {oem, sizeof(oem)}; }
	constexpr std::string_view oem_table_view() const { return {oem_table, sizeof(oem_table)}; }
	constexpr std::string_view creator_view() const { return {creator, sizeof(creator)}; }
};
static_assert(sizeof(Table) == 44);

// acpi::table(index, out) -> fills a Table (out exactly sizeof(Table)
// bytes); false past the last table (or without ACPI). Call the overload
// below.
[[nodiscard]] bool table(std::uint32_t index, std::span<char> out);

[[nodiscard]] inline bool table(const std::uint32_t index, Table &table)
{
	return acpi::table(index, std::span<char>{reinterpret_cast<char *>(&table), sizeof(table)});
}

// acpi::read(index, offset, out) -> how many bytes of table index, from
// offset, were copied into out: up to out.size(), fewer at its end, 0 from
// its end on; NONE if there is no such table
std::uint32_t read(std::uint32_t index, std::uint32_t offset, std::span<char> out);

// acpi::find(signature) -> the index of the first table with this
// signature ("HPET"), NONE if there is none
std::uint32_t find(std::string_view signature);

// acpi::restart(): restarts the machine at once; doesn't return. Carried
// out on the boot processor: the FADT's reset register if it has one, else
// the reset control register 0xCF9, the keyboard controller, a triple
// fault. What is written but not yet on the disks is lost: flush them
// first (ata::flush_all). For programs of clearances 0-3 only
// (programs::CLEARANCE_PRIVILEGED_USERS and up: sbin/reboot, run with sudo); a
// program of a higher clearance number that calls it is ended.
void restart();

} // namespace acpi
