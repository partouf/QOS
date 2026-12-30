#pragma once

// QOS filesystem: on-disk structures (see Docs/FileSys.txt).
// The NASM equivalents are in Src/include/fs.inc; keep both in sync.
//
// Disk layout: sector 1 boot sector, sector 2 VDIR table (the
// directories), sector 3 root directory file table. Other directories
// have their file table in the sector their VDIR entry points to.
// Sectors are numbered from 1, like the BIOS CHS sector numbers.
//
// All structures are packed: 16-bit fields sit at odd offsets.
//
// A file is one run of sectors, exactly as many as its size needs (its
// span, calculated: FileEntry::span()); an empty file has none, and its
// sector is only where it starts growing.

#include "qos/string.h"

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace qos::storage::fs {

constexpr std::uint32_t SECTOR_SIZE = 512;
constexpr std::uint16_t SECTOR_BOOT = 1;
constexpr std::uint16_t SECTOR_VDIR = 2;
constexpr std::uint16_t SECTOR_ROOT = 3;

constexpr std::size_t NAME_LENGTH = 12;	// file names: zero padded, not zero terminated when 12 long
constexpr std::size_t DIR_NAME_LENGTH = 14;	// directory names, likewise
constexpr std::size_t MAX_DIRECTORIES = 25;	// in the VDIR table, plus the root directory
constexpr std::size_t MAX_FILES = 25;		// per file table (a directory may have several)
constexpr std::uint32_t MAX_SECTOR = 0xFFFF;	// sector numbers are 16 bits (disks up to 32MB)

// The attribute byte of a file entry: flags, except for the special value
// ATTR_CORE. Bits without a name are reserved (0).
constexpr std::uint8_t ATTR_EXECUTABLE = 1u << 0;	// a program QKernel may run
constexpr std::uint8_t ATTR_MODULE = 1u << 1;		// a ring 0 module QKernel may load
// QCore, QCore2 and QKernel; the boot sector and stage 1 only load files
// with exactly this value. All bits set, so a core file counts as executable.
constexpr std::uint8_t ATTR_CORE = 0xFF;

// A file's owning clearance (FileEntry::clearance): 0 the highest privilege, up to
// CLEARANCE_LOWEST. A program of clearance c may change only files of clearance c and
// higher (the module fs; Docs/FileSys.txt).
constexpr std::uint8_t CLEARANCE_SYSTEM = 0;		// wheel/root: the kernel's files
constexpr std::uint8_t CLEARANCE_MODULES = 1;		// mods/
constexpr std::uint8_t CLEARANCE_DAEMONS = 2;
constexpr std::uint8_t CLEARANCE_PRIVILEGED_USERS = 3;	// not used yet
constexpr std::uint8_t CLEARANCE_USERS = 4;			// bin, test, lib, etc
constexpr std::uint8_t CLEARANCE_LOWEST = 9;

// One directory in the VDIR table
struct [[gnu::packed]] DirEntry {
	char name[DIR_NAME_LENGTH];
	std::uint16_t file_table_sector;
	std::uint8_t options[4];		// "extra options", unused

	// the name without its zero padding
	constexpr std::string_view name_view() const { return {name, qos::strnlen(name, sizeof(name))}; }
};

// Sector 2
struct [[gnu::packed]] VdirTable {
	std::uint8_t directory_count;
	std::uint8_t reserved[11];
	DirEntry directories[MAX_DIRECTORIES];
};

// One file in a file table
struct [[gnu::packed]] FileEntry {
	char name[NAME_LENGTH];
	std::uint8_t attributes;
	std::uint16_t sector;			// first sector of the file
	std::uint8_t clearance;			// the owning clearance (CLEARANCE_SYSTEM ...)
	std::uint32_t size;			// in bytes

	// the name without its zero padding
	constexpr std::string_view name_view() const { return {name, qos::strnlen(name, sizeof(name))}; }

	// the sectors it takes (a shift: SECTOR_SIZE is a power of two)
	constexpr std::uint32_t span() const { return size / SECTOR_SIZE + (size % SECTOR_SIZE != 0 ? 1 : 0); }
};

// One sector of a directory's files (the first: sector 3 for the root
// directory). A directory with more than fit goes on in another: a linked
// list. The boot sector and stage 1 only look in the root's first.
struct [[gnu::packed]] FileTable {
	std::uint8_t file_count;		// in this sector
	std::uint8_t extended;			// EXTENDED: next_sector is another FileTable of the directory
	std::uint16_t next_sector;
	std::uint8_t reserved[8];
	FileEntry files[MAX_FILES];

	static constexpr std::uint8_t EXTENDED = 1;

	// how many of files are in use, whatever the disk says
	constexpr std::uint32_t count() const { return file_count < MAX_FILES ? file_count : MAX_FILES; }
};

static_assert(sizeof(DirEntry) == 20);
static_assert(offsetof(DirEntry, file_table_sector) == 14);
static_assert(offsetof(DirEntry, options) == 16);

static_assert(sizeof(VdirTable) == SECTOR_SIZE);
static_assert(offsetof(VdirTable, directories) == 12);

static_assert(sizeof(FileEntry) == 20);
static_assert(offsetof(FileEntry, attributes) == 12);
static_assert(offsetof(FileEntry, sector) == 13);
static_assert(offsetof(FileEntry, clearance) == 15);
static_assert(offsetof(FileEntry, size) == 16);

static_assert(sizeof(FileTable) == SECTOR_SIZE);
static_assert(offsetof(FileTable, extended) == 1);
static_assert(offsetof(FileTable, next_sector) == 2);
static_assert(offsetof(FileTable, files) == 12);

} // namespace qos::storage::fs
