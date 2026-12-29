#pragma once

// Handed from stage 2 to QKernel: stage 2 jumps to QKernel's _start with
// EAX = const BootInfo *. The struct lives in stage 2's memory, which
// QKernel may reuse, so QKernel copies it first.
//
// No member initialisers on purpose: a global BootInfo is then simply
// zero (in .bss, no bytes in the image, no constructor). Stage 2 fills in
// every field, including magic and size, before the handover.

#include "qos/string.h"

#include <cstdint>
#include <string_view>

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

// A file stage 2 loaded for QKernel (a program or a module)
struct BootFile {
	char path[24];			// "bin/ls", "mods/fs": zero padded
	std::uint32_t address;		// physical, page aligned
	std::uint32_t size;		// bytes
	bool executable;		// the file system marks it as a program (QOS: ATTR_EXECUTABLE)

	constexpr std::string_view path_view() const { return {path, qos::strnlen(path, sizeof(path))}; }
};

struct BootInfo {
	static constexpr std::uint32_t MEMORY_MAP_MAX = 32;
	static constexpr std::uint32_t FILES_MAX = 32;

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

	// The files stage 2 loaded: the modules it takes to read the disk
	// (mods/pci, mods/ata, mods/fs, each only if of clearance 0 or 1; QKernel
	// loads everything else through them) and the trusted keys
	// (etc/trusted_keys, only if of clearance 0: Docs/Signing.md), one
	// after another from FILES_ADDRESS, each starting on a new page.
	// QKernel keeps their frames in use.
	std::uint32_t file_count;
	BootFile files[FILES_MAX];

	// The boot disk as an image in memory, when memdisk (Syslinux's, e.g.
	// started by GRUB's linux16) emulates it: its physical address and
	// size in sectors; 0 and 0 for a real disk. QOS then reads its files
	// from there (module fs), not through the module ata.
	std::uint32_t ram_disk_address;
	std::uint32_t ram_disk_sectors;
};

// QKernel's load and run address (Src/Root/qkernel.ld)
constexpr std::uintptr_t QKERNEL_ADDRESS = 0x100000;

// Where stage 2 loads the boot files: physical memory that QKernel's first
// 4MB maps 1:1, above QKernel itself, up to the end of that 4MB
constexpr std::uintptr_t FILES_ADDRESS = 0x200000;
constexpr std::uintptr_t FILES_END = 0x400000;


} // namespace qos
