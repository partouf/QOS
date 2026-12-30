#pragma once

// The QOS file system's on-disk format (Docs/FileSys.txt), independent of
// the OS sources (Src/include/fs.inc, qos/storage/fs.h describe the same).
//
// 1 sector = 512 bytes, numbered from 1:
//   sector 1  boot sector
//   sector 2  VDIR table: count (1 byte), 11 reserved bytes, then up to
//             25 directory records of 20 bytes: name (14), file table
//             sector (2), options (4)
//   sector 3  root directory file table
//   a file table: count (1 byte), extended (1; 1: the directory goes on
//             in another file table), that one's sector (2), 8 reserved
//             bytes, then up to 25 file records of 20 bytes: name (12),
//             attributes (1), first sector (2), owning clearance (1),
//             size in bytes (4)
// Names are zero padded, not zero terminated at full length. A file is
// one contiguous run of sectors, as many as its size needs (span(),
// calculated; an empty file has none: its sector is where it starts
// growing). One level of directories.
//
// The structs here are the decoded form: decode/encode read and write
// the fields byte by byte, little-endian, so nothing depends on the
// host's struct layout. Reserved bytes and options are kept as they were.

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace qosfs {

constexpr std::uint32_t SECTOR_SIZE = 512;
constexpr std::uint16_t SECTOR_BOOT = 1;
constexpr std::uint16_t SECTOR_VDIR = 2;
constexpr std::uint16_t SECTOR_ROOT = 3;
constexpr std::uint32_t MAX_SECTOR = 0xFFFF;	// sector numbers are 16 bits

constexpr std::size_t NAME_LENGTH = 12;
constexpr std::size_t DIR_NAME_LENGTH = 14;
constexpr std::size_t MAX_DIRECTORIES = 25;	// in the VDIR table, plus the root
constexpr std::size_t MAX_FILES = 25;		// per file table
constexpr std::size_t HEADER_SIZE = 12;
constexpr std::size_t VDIR_RESERVED_SIZE = 11;
constexpr std::size_t FILE_TABLE_RESERVED_SIZE = 8;
constexpr std::size_t RECORD_SIZE = 20;
constexpr std::uint32_t MAX_FILE_SIZE = 0xFFFFFFFF;	// the size field is 32 bits

constexpr std::uint8_t ATTR_EXECUTABLE = 0x01;
constexpr std::uint8_t ATTR_MODULE = 0x02;	// a ring 0 module QKernel may load
constexpr std::uint8_t ATTR_CORE = 0xFF;	// QCore, QCore2, QKernel: the loaders only accept these

// The owning clearance of a file: 0 the highest privilege, up to CLEARANCE_LOWEST
// (Docs/FileSys.txt). A program of clearance c changes only files of clearance c
// and higher.
constexpr std::uint8_t CLEARANCE_SYSTEM = 0;	// wheel/root: the kernel's files
constexpr std::uint8_t CLEARANCE_MODULES = 1;
constexpr std::uint8_t CLEARANCE_DAEMONS = 2;
constexpr std::uint8_t CLEARANCE_PRIVILEGED_USERS = 3;	// not used yet
constexpr std::uint8_t CLEARANCE_USERS = 4;	// bin, test, lib, etc
constexpr std::uint8_t CLEARANCE_LOWEST = 9;

struct FileEntry {
	std::string name;
	std::uint8_t attributes = 0;
	std::uint16_t sector = 0;	// first sector
	std::uint8_t clearance = CLEARANCE_USERS;	// the owning clearance; new files: users
	std::uint32_t size = 0;		// bytes

	bool core() const { return attributes == ATTR_CORE; }
	// the sectors it takes
	std::uint32_t span() const { return size / SECTOR_SIZE + (size % SECTOR_SIZE != 0 ? 1 : 0); }
	bool executable() const { return (attributes & ATTR_EXECUTABLE) != 0; }
	bool module() const { return (attributes & ATTR_MODULE) != 0; }
};

struct FileTable {
	std::uint16_t sector = 0;	// where the table is
	std::optional<std::uint16_t> next;	// the directory's next table
	std::array<unsigned char, FILE_TABLE_RESERVED_SIZE> reserved{};
	std::vector<FileEntry> files;

	std::optional<std::size_t> find(std::string_view name) const;
};

struct DirEntry {
	std::string name;
	std::uint16_t table_sector = 0;
	std::array<unsigned char, 4> options{};
};

struct Vdir {
	std::array<unsigned char, VDIR_RESERVED_SIZE> reserved{};
	std::vector<DirEntry> directories;

	std::optional<std::size_t> find(std::string_view name) const;
};

// The count byte of a table sector, before decoding (check reports a bad one itself).
std::uint8_t table_count(std::span<const unsigned char> sector);

// Throw Error if the count is over its maximum.
Vdir decode_vdir(std::span<const unsigned char> sector);
FileTable decode_file_table(std::uint16_t number, std::span<const unsigned char> sector);

// Overwrite the whole sector.
void encode_vdir(const Vdir &vdir, std::span<unsigned char> sector);
void encode_file_table(const FileTable &table, std::span<unsigned char> sector);

// Sectors needed for that many bytes.
std::uint32_t sectors_for(std::uint32_t bytes);

} // namespace qosfs
