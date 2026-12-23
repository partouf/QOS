#pragma once

// ACPI, as far as QKernel needs it (Src/cpp/kernel/devices/acpi.cpp): the MADT
// ("APIC" table), which says where the local APIC and the I/O APICs are,
// which processors there are and how ISA IRQs map to the I/O APIC's inputs
// (GSIs). See Docs/APIC.md.
//
//   qos::acpi::Madt madt;
//   if (qos::acpi::read_madt(madt)) { ... madt.io_apics[0].address ... }
//
// The RSDP is searched where the BIOS puts it (the first 1KB of the EBDA,
// then 0xE0000-0xFFFFF, on 16-byte boundaries); then the RSDT (32-bit table
// addresses; ACPI 1.0 and later all have one) is walked for the MADT. Every
// structure's checksum is checked. The tables are RAM above the 4MB that is
// mapped, so they are read through paging::SCRATCH_PAGE, a page at a time:
// not while something else uses that page.

#include "qos/qos.h"
#include "qos/modules/acpi.h"

#include <cstdint>
#include <string_view>

namespace qos::acpi {

constexpr std::uint32_t MAX_PROCESSORS = 256;	// as many as there are 8-bit APIC IDs
constexpr std::uint32_t MAX_IO_APICS = 4;
constexpr std::uint32_t MAX_OVERRIDES = 16;

// A local APIC of the MADT (type 0): one per processor
struct Processor {
	std::uint8_t acpi_id;
	std::uint8_t apic_id;
	bool enabled;		// usable now (flags bit 0)
};

// An I/O APIC (type 1): its inputs are GSIs gsi_base, gsi_base + 1, ...
struct IoApic {
	std::uint8_t id;
	std::uint32_t address;	// physical
	std::uint32_t gsi_base;
};

// An interrupt source override (type 2): ISA IRQ irq arrives on GSI gsi
// (otherwise IRQ n = GSI n, edge-triggered, active high)
struct Override {
	std::uint8_t irq;
	std::uint32_t gsi;
	std::uint16_t flags;	// MPS INTI flags: polarity bits 0-1, trigger mode bits 2-3
};

// MPS INTI flags (Override::flags)
constexpr std::uint16_t POLARITY_MASK = 0x3;
constexpr std::uint16_t POLARITY_HIGH = 0x1;
constexpr std::uint16_t POLARITY_LOW = 0x3;
constexpr std::uint16_t TRIGGER_MASK = 0xC;
constexpr std::uint16_t TRIGGER_EDGE = 0x4;
constexpr std::uint16_t TRIGGER_LEVEL = 0xC;

// What the MADT says. Counts are what the table holds; only the first MAX_*
// entries are kept.
struct Madt {
	std::uint32_t lapic_address;	// physical
	bool has_8259;			// PCAT_COMPAT: an 8259 PIC to mask
	std::uint32_t processor_count;
	Processor processors[MAX_PROCESSORS];
	std::uint32_t io_apic_count;
	IoApic io_apics[MAX_IO_APICS];
	std::uint32_t override_count;
	Override overrides[MAX_OVERRIDES];
};

// Find and read the MADT; false if there is no RSDP, RSDT or MADT, or a
// checksum is wrong (madt then holds nothing useful)
QOS_CALL bool read_madt(Madt &madt);

// Every table, numbered as qos/modules/acpi.h says (the RSDT, its tables,
// the FACS and DSDT after the FADT); the list is made the first time it is
// needed, at most MAX_TABLES. Through the scratch page, like everything here.
constexpr std::uint32_t MAX_TABLES = 32;

// Number of tables (0 without ACPI)
QOS_CALL std::uint32_t table_count();

// Table index's header and address; false past the last one. The checksum
// is checked here (the whole table is read for that).
QOS_CALL bool table(std::uint32_t index, ::acpi::Table &table);

// Up to count bytes of table index from offset into out; the number
// copied (fewer at its end, 0 from its end on), ::acpi::NONE if no such table
QOS_CALL std::uint32_t read(std::uint32_t index, std::uint32_t offset, void *out, std::uint32_t count);

// The index of the first table with this signature, ::acpi::NONE if none
QOS_CALL std::uint32_t find(std::string_view signature);

// Restart the machine (Src/cpp/kernel/devices/restart.cpp), with
// interrupts off, trying each way in turn: the FADT's reset register if the
// FADT says it has one (RESET_REG_SUP; in I/O or memory space), the reset
// control register 0xCF9, the keyboard controller, a triple fault. Disks
// are not flushed here (that is the module ata's: whoever restarts asks it
// first). On the boot processor.
[[noreturn]] QOS_CALL void restart();

// Register table, read, find and restart as QKernel's module "acpi" (acpi_module.cpp)
QOS_CALL bool register_exports();

} // namespace qos::acpi
