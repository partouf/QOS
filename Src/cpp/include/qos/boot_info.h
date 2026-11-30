#pragma once

// Handed from stage 2 to QKernel: stage 2 jumps to QKernel's _start with
// EAX = const BootInfo *. The struct lives in stage 2's memory, which
// QKernel may reuse, so QKernel copies it first.
//
// No member initialisers on purpose: a global BootInfo is then simply
// zero (in .bss, no bytes in the image, no constructor). Stage 2 fills in
// every field, including magic and size, before the handover.

#include <cstdint>

namespace qos {

// One range of physical memory, as returned by BIOS INT 15h AX=E820h
struct [[gnu::packed]] MemoryRange {
	enum Type : std::uint32_t {
		USABLE = 1,		// free RAM
		RESERVED = 2,
		ACPI_RECLAIMABLE = 3,	// ACPI tables, free once read
		ACPI_NVS = 4,		// must be preserved
		BAD = 5,
	};

	std::uint64_t base;
	std::uint64_t length;
	std::uint32_t type;
};
static_assert(sizeof(MemoryRange) == 20);

struct BootInfo {
	static constexpr std::uint32_t MEMORY_MAP_MAX = 32;

	static constexpr std::uint32_t MAGIC = 0x424F4F51;	// "QBOO" in memory

	std::uint32_t magic;			// MAGIC
	std::uint32_t size;			// sizeof(BootInfo), for later, larger versions
	std::uint8_t boot_drive;
	std::uint8_t vga_attr;
	std::uint32_t vga_cursor;		// where stage 2 stopped printing

	// From the BIOS (E820), in the order it reported them; 0 entries if
	// the BIOS doesn't support E820
	std::uint32_t memory_map_count;
	MemoryRange memory_map[MEMORY_MAP_MAX];

	// The program file stage 2 loaded (the file Hello), size 0 if none.
	// QKernel keeps the frames in use until it has loaded the program.
	std::uint32_t program_address;
	std::uint32_t program_size;
};

// QKernel's load and run address (Src/Root/qkernel.ld)
constexpr std::uintptr_t QKERNEL_ADDRESS = 0x100000;

// Where stage 2 loads the program file: physical memory that QKernel's
// first 4MB maps 1:1, above QKernel itself
constexpr std::uintptr_t PROGRAM_ADDRESS = 0x200000;

} // namespace qos
