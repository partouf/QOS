// ACPI: find and read the MADT (see qos/kernel/acpi.h)
#include "qos/kernel/acpi.h"
#include "qos/memory.h"
#include "qos/kernel/paging.h"

#include <cstdint>

// Internal to this file
namespace qos::acpi::detail {

// The header every ACPI table starts with
struct [[gnu::packed]] Header {
	char signature[4];
	std::uint32_t length;		// including this header
	std::uint8_t revision;
	std::uint8_t checksum;
	char oem[6];
	char oem_table[8];
	std::uint32_t oem_revision;
	std::uint32_t creator;
	std::uint32_t creator_revision;
};
static_assert(sizeof(Header) == 36);

constexpr std::uint32_t RSDP_SIZE = 20;		// the ACPI 1.0 part, which has the checksum
constexpr std::uint32_t RSDP_REVISION = 15;
constexpr std::uint32_t RSDP_RSDT = 16;
constexpr std::uint32_t MADT_LAPIC_ADDRESS = 36;	// after the header: local APIC address
constexpr std::uint32_t MADT_FLAGS = 40;	// bit 0: PCAT_COMPAT
constexpr std::uint32_t MADT_ENTRIES = 44;
constexpr std::uint32_t MAX_TABLE_LENGTH = 0x100000;	// a sanity limit on a table's length
constexpr std::uint32_t FADT_FACS = 36;		// the FADT's 32-bit FACS address
constexpr std::uint32_t FADT_DSDT = 40;		// and DSDT address

// Copy length bytes of physical memory to out, through the scratch page
void read_physical(std::uintptr_t physical, void *out, std::uint32_t length)
{
	auto *bytes = static_cast<std::uint8_t *>(out);
	while (length > 0) {
		const auto offset = physical & (paging::PAGE_SIZE - 1);
		const auto part = paging::PAGE_SIZE - offset < length ? paging::PAGE_SIZE - offset : length;
		paging::map(paging::SCRATCH_PAGE, frames::frame_at(physical), paging::NO_EXECUTE);	// present, read-only, kernel
		memcpy(bytes, reinterpret_cast<const void *>(paging::SCRATCH_PAGE + offset), part);
		paging::unmap(paging::SCRATCH_PAGE);
		physical += part;
		bytes += part;
		length -= part;
	}
}

// Whether the bytes of a table add up to 0 (mod 256)
bool checksum_ok(std::uintptr_t physical, std::uint32_t length)
{
	std::uint8_t sum = 0;
	std::uint8_t chunk[256];
	while (length > 0) {
		const auto part = length < sizeof(chunk) ? length : sizeof(chunk);
		read_physical(physical, chunk, part);
		for (std::uint32_t i = 0; i < part; ++i) {
			sum += chunk[i];
		}
		physical += part;
		length -= part;
	}
	return sum == 0;
}

// The RSDP's address (below 1MB, mapped 1:1), 0 if there is none
std::uintptr_t find_rsdp()
{
	const std::uintptr_t ebda = std::uintptr_t{peek<std::uint16_t>(0x40E)} << 4;	// BIOS data area: EBDA segment
	const std::uintptr_t ranges[2][2] = {{ebda, ebda + 1024}, {0xE0000, 0x100000}};
	for (const auto &range : ranges) {
		if (range[0] == 0) {
			continue;	// no EBDA
		}
		for (std::uintptr_t at = range[0]; at + RSDP_SIZE <= range[1]; at += 16) {
			if (memcmp(reinterpret_cast<const void *>(at), "RSD PTR ", 8) != 0) {
				continue;
			}
			std::uint8_t sum = 0;
			for (std::uint32_t i = 0; i < RSDP_SIZE; ++i) {
				sum += peek(at + i);
			}
			if (sum == 0) {
				return at;
			}
		}
	}
	return 0;
}

// The tables, in the order of qos/modules/acpi.h (made by scan())
std::uintptr_t table_addresses[MAX_TABLES];
std::uint32_t listed_count;
bool tables_listed;

void list_table(const std::uintptr_t address)
{
	if (address == 0 || listed_count == MAX_TABLES) {
		return;
	}
	for (std::uint32_t i = 0; i < listed_count; ++i) {
		if (table_addresses[i] == address) {
			return;
		}
	}
	table_addresses[listed_count++] = address;
}

// The length a table says it has (at offset 4, the FACS included), 0 if
// it isn't sensible
std::uint32_t length_of(const std::uintptr_t address)
{
	std::uint32_t length;
	read_physical(address + 4, &length, sizeof(length));
	return length >= 8 && length <= MAX_TABLE_LENGTH ? length : 0;
}

// Make the list once: the RSDT (if its signature, length and checksum are
// right), its tables, and after the FADT its FACS and DSDT
void list_tables()
{
	if (tables_listed) {
		return;
	}
	tables_listed = true;
	const auto rsdp = find_rsdp();
	if (rsdp == 0) {
		return;
	}
	const std::uintptr_t rsdt = peek<std::uint32_t>(rsdp + RSDP_RSDT);
	Header header;
	read_physical(rsdt, &header, sizeof(header));
	if (memcmp(header.signature, "RSDT", 4) != 0 || header.length < sizeof(header) || header.length > MAX_TABLE_LENGTH
		|| !checksum_ok(rsdt, header.length)) {
		return;
	}
	list_table(rsdt);
	for (std::uint32_t i = 0; i < (header.length - sizeof(header)) / 4; ++i) {
		std::uint32_t address;
		read_physical(rsdt + sizeof(header) + i * 4, &address, sizeof(address));
		list_table(address);
		char signature[4];
		read_physical(address, signature, sizeof(signature));
		if (memcmp(signature, "FACP", 4) == 0 && length_of(address) >= FADT_DSDT + 4) {
			std::uint32_t facs_dsdt[2];
			read_physical(address + FADT_FACS, facs_dsdt, sizeof(facs_dsdt));
			list_table(facs_dsdt[0]);
			list_table(facs_dsdt[1]);
		}
	}
}

// Record one entry of the MADT in our copy (madt), by type; length = the
// entry's length byte (types that are shorter than their fields are
// ignored). The table itself is only read.
void record_entry(Madt &madt, const std::uint8_t *entry, const std::uint32_t length)
{
	const auto word = [entry](const std::uint32_t at) {
		std::uint32_t value;
		memcpy(&value, entry + at, sizeof(value));
		return value;
	};
	const auto half = [entry](const std::uint32_t at) {
		std::uint16_t value;
		memcpy(&value, entry + at, sizeof(value));
		return value;
	};
	switch (entry[0]) {
	case 0:		// processor local APIC (8 bytes): acpi id, apic id, flags
		if (length < 8) {
			return;
		}
		if (madt.processor_count < MAX_PROCESSORS) {
			madt.processors[madt.processor_count] = Processor{entry[2], entry[3], (word(4) & 1) != 0};
		}
		++madt.processor_count;
		break;
	case 1:		// I/O APIC (12 bytes): id, reserved, address, GSI base
		if (length < 12) {
			return;
		}
		if (madt.io_apic_count < MAX_IO_APICS) {
			madt.io_apics[madt.io_apic_count] = IoApic{entry[2], word(4), word(8)};
		}
		++madt.io_apic_count;
		break;
	case 2:		// interrupt source override (10 bytes): bus, IRQ, GSI, flags
		if (length < 10) {
			return;
		}
		if (madt.override_count < MAX_OVERRIDES) {
			madt.overrides[madt.override_count] = Override{entry[3], word(4), half(8)};
		}
		++madt.override_count;
		break;
	default:	// NMI sources, local APIC NMI, address override, x2APIC, ...: not used (yet)
		break;
	}
}

} // namespace qos::acpi::detail

using namespace qos::acpi::detail;

namespace qos::acpi {

QOS_CALL bool read_madt(Madt &madt)
{
	madt = Madt{};
	::acpi::Table madt_table;
	if (!qos::acpi::table(find("APIC"), madt_table) || (madt_table.flags & ::acpi::CHECKSUM_OK) == 0 || madt_table.length < MADT_ENTRIES) {
		return false;
	}
	const std::uintptr_t address = madt_table.address;
	Header header;
	read_physical(address, &header, sizeof(header));
	std::uint32_t fields[2];
	read_physical(address + MADT_LAPIC_ADDRESS, fields, sizeof(fields));
	madt.lapic_address = fields[0];
	madt.has_8259 = (fields[1] & 1) != 0;

	// The entries: type, length, then the rest (at most 255 bytes)
	std::uint8_t entry[256];
	for (std::uint32_t at = MADT_ENTRIES; at + 2 <= header.length;) {
		read_physical(address + at, entry, 2);
		const std::uint32_t length = entry[1];
		if (length < 2 || at + length > header.length) {
			break;	// malformed: keep what was read so far
		}
		read_physical(address + at, entry, length);
		record_entry(madt, entry, length);
		at += length;
	}
	return true;
}

} // namespace qos::acpi

namespace qos::acpi {

QOS_CALL std::uint32_t table_count()
{
	list_tables();
	return listed_count;
}

QOS_CALL bool table(const std::uint32_t index, ::acpi::Table &table)
{
	list_tables();
	if (index >= listed_count) {
		return false;
	}
	const auto address = table_addresses[index];
	table = ::acpi::Table{};
	table.index = index;
	table.address = address;
	table.length = length_of(address);
	read_physical(address, table.signature, sizeof(table.signature));
	if (memcmp(table.signature, "FACS", 4) == 0 || table.length < sizeof(Header)) {
		memset(table.oem, ' ', sizeof(table.oem));
		memset(table.oem_table, ' ', sizeof(table.oem_table));
		memset(table.creator, ' ', sizeof(table.creator));
		return true;	// no header to tell more
	}
	Header header;
	read_physical(address, &header, sizeof(header));
	table.revision = header.revision;
	table.flags = ::acpi::HAS_HEADER | (checksum_ok(address, table.length) ? ::acpi::CHECKSUM_OK : 0);
	memcpy(table.oem, header.oem, sizeof(table.oem));
	memcpy(table.oem_table, header.oem_table, sizeof(table.oem_table));
	table.oem_revision = header.oem_revision;
	memcpy(table.creator, &header.creator, sizeof(table.creator));
	table.creator_revision = header.creator_revision;
	return true;
}

QOS_CALL std::uint32_t read(const std::uint32_t index, const std::uint32_t offset, void *out, std::uint32_t count)
{
	list_tables();
	if (index >= listed_count) {
		return ::acpi::NONE;
	}
	const auto length = length_of(table_addresses[index]);
	if (offset >= length) {
		return 0;
	}
	if (count > length - offset) {
		count = length - offset;
	}
	read_physical(table_addresses[index] + offset, out, count);
	return count;
}

QOS_CALL std::uint32_t find(const std::string_view signature)
{
	list_tables();
	for (std::uint32_t i = 0; i < listed_count; ++i) {
		char found[4];
		read_physical(table_addresses[i], found, sizeof(found));
		if (signature.size() == 4 && memcmp(found, signature.data(), 4) == 0) {
			return i;
		}
	}
	return ::acpi::NONE;
}

} // namespace qos::acpi
