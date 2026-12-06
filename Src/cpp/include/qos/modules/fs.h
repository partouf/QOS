#pragma once

// The interface of the ring 0 module fs (Src/modules/fs/): files, the QOS
// way rather than POSIX. Built up function by function. Plain C++: it
// needs nothing from QOS.
//
// The module includes this header and defines the functions declared
// here; programs call them like any function (imports bound by QKernel,
// see qos/modules/testmod.h). Paths are std::string_view: the kernel
// checks that the text lies in the calling program's memory. Results the
// module writes go into a std::span<char> that the kernel has checked the
// program may write.
//
// The files are those of the first ATA disk (through the module ata);
// without one the module isn't installed. Paths are "name" (the root) or
// "directory/name": "bin/ls". If another ATA disk holds a FAT16 volume,
// every file comes from that one instead (Docs/Fat16.md): paths may then
// be deeper ("docs/deeper/note.txt") and are compared without regard to
// case, and fs::write grows a file by clusters.

#include <cstdint>
#include <span>
#include <string_view>

namespace fs {

// What a path names
enum class Type : std::uint32_t {
	NOT_FOUND = 0,
	REGULAR = 1,	// a file
	DIRECTORY = 2,
};

constexpr std::uint32_t NO_SIZE = 0xFFFFFFFF;

// fs::exists(path) -> whether path names a file or a directory ("" is the
// root, which always exists)
bool exists(std::string_view path);

// fs::size(path) -> the file's size in bytes, NO_SIZE if there's no such file
std::uint32_t size(std::string_view path);

// fs::read(path, offset, buffer) -> how many bytes of the file from offset
// were read into buffer: up to buffer.size(), fewer at the end of the
// file, 0 from its end on; NO_SIZE if there is no such file or reading
// fails. Stateless (like POSIX pread): no open or close, every call finds
// the file by its path.
std::uint32_t read(std::string_view path, std::uint32_t offset, std::span<char> buffer);

// fs::write(path, offset, data) -> how many bytes of data were written into
// the file from offset. Writing past the size makes the file grow: a QOS
// file is one run of sectors: it takes the sectors after it if they are
// free, else moves to a free run; fewer bytes are written when there is
// no room (up to the end of its last sector). NO_SIZE if there is no such
// file, offset is past its size (no holes), it is a core file (QCore,
// QCore2, QKernel) or the disk fails. When it returns, the data and the
// new size are on the medium (the data written first). Stateless like
// read().
std::uint32_t write(std::string_view path, std::uint32_t offset, std::span<const char> data);

// fs::create(path) -> whether a new empty file was made at path (its
// directory must exist, nothing by that name may), not executable. Names:
// on the QOS format up to 12 characters; on FAT16 only names that fit 8.3
// with each part in one case ("new.txt", "NEW.TXT"; not "New.txt" or
// longer names).
bool create(std::string_view path);

// fs::remove(path) -> whether the file at path (not a directory, not a
// core file) was deleted.
bool remove(std::string_view path);

// fs::rename(from, to) -> whether the file at from (not a directory, not a
// core file) is now at to: another name, another directory, or both; its
// data stays where it is. A file at to is replaced (not a directory, not a
// core file); to's directory must exist. Names as for create (QOS format:
// 12 characters; FAT16: 8.3). Moving to another directory writes the new
// entry before it removes the old one: cut short, the file is in both.
bool rename(std::string_view from, std::string_view to);

// Entry::flags
constexpr std::uint32_t EXECUTABLE = 1u << 0;	// a program that may be run

// One entry of a directory, as fs::entry fills it
struct Entry {
	Type type;
	std::uint32_t size;		// in bytes; NO_SIZE for a directory
	std::uint32_t flags;		// EXECUTABLE
	std::uint32_t name_length;	// the whole name's length; name holds at
	char name[48];			// most 48 characters of it (64 bytes in all)
};
static_assert(sizeof(Entry) == 64);

// fs::entry(directory, index, entry) -> whether directory ("" is the root)
// has an entry index; if so, it is written into entry, which must be
// exactly sizeof(Entry) bytes. Entries are numbered from 0 and keep their
// order. False past the last entry or if there's no such directory.
// (Exported with a byte span, which the kernel checks the program may
// write; call it through the overload below.)
bool entry(std::string_view directory, std::uint32_t index, std::span<char> entry);

inline bool entry(const std::string_view directory, const std::uint32_t index, Entry &entry)
{
	return fs::entry(directory, index, std::span<char>{reinterpret_cast<char *>(&entry), sizeof(entry)});
}

// fs::status(path, entry) -> whether path names something ("" is the root
// directory); if so, entry is filled as by fs::entry: type, size, flags
// and the last part of the path as name. entry must be exactly
// sizeof(Entry) bytes. (Exported with a byte span; call it through the
// overload below.)
bool status(std::string_view path, std::span<char> entry);

inline bool status(const std::string_view path, Entry &entry)
{
	return fs::status(path, std::span<char>{reinterpret_cast<char *>(&entry), sizeof(entry)});
}

// Only what the path names: NOT_FOUND if nothing
inline Type type(const std::string_view path)
{
	Entry entry;
	return fs::status(path, entry) ? entry.type : Type::NOT_FOUND;
}

} // namespace fs
