#pragma once

// The interface of the ring 0 module fs (Src/modules/fs/): files, the QOS
// way rather than POSIX. Plain C++: it needs nothing from QOS.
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
// "directory/name": "bin/ls". If another ATA disk holds a FAT volume with
// QOS's modules (a directory mods), every file comes from that one instead
// (Docs/Fat16.md, Docs/Fat32.md): paths may then
// be deeper ("docs/deeper/note.txt") and are compared without regard to
// case, and fs::write grows a file by clusters.

#include "qos/modules/sockets.h"

#include <cstdint>
#include <span>
#include <string_view>
#if __STDC_HOSTED__
#include <string>	// the overloads with a whole name: modules and programs (QKernel is freestanding)
#endif

namespace fs {

// What a path names
enum class Type : std::uint32_t {
	REGULAR = 1,	// a file
	DIRECTORY = 2,
	LINK = 3,	// a name for another path (fs::target): in layers
			// (proc/self/exe), and those of LINKS_FILE (below). fs
			// follows the latter on a path (etc/ssl/x), not the
			// layers' ones; the last link of a path libposix follows
			// (open, stat)
	DEVICE = 4,	// not stored: reading and writing do what it is (/dev/
			// null, zero, urandom); offsets don't matter; size 0,
			// fs::size gives NO_SIZE. Only in layers
	STREAM = 5,	// under STREAMS: bytes on their way from a writer to a
			// reader (below); fs::size gives NO_SIZE, fs::status
			// the bytes in it now
};

constexpr std::uint64_t NO_SIZE = 0xFFFFFFFFFFFFFFFF;	// a size (64 bits): there is none

// What the calls that give a count of bytes (32 bits: read, write, target,
// send, ...) give when they failed. Not NO_SIZE: a count never equals that,
// and the compiler doesn't say so.
constexpr std::uint32_t FAILED = 0xFFFFFFFF;

// The most bytes one read or write takes; of more, the first so many
constexpr std::uint32_t MOST_AT_ONCE = 1024 * 1024 * 1024;

// Streams: what "a | b" goes through (Docs/FsLayers.md). fs::create(
// "streams/NAME") makes one, a buffer of STREAM_SIZE bytes in memory, for
// the caller and the programs of its family (programs::family): others
// don't see it. fs::write adds to it and fs::read takes out what is in it,
// oldest first, whatever the offset. Both return at once: NOT_YET if the
// stream is empty or full now, but may not stay so. Its ends are counted:
// the standard streams of programs that lead to it (channels::connect_file).
// Once the last writer is gone, read gives what is left and then 0; once
// the last reader is gone, write gives FAILED. A write of at most
// STREAM_PIECE bytes goes in whole or not at all. fs::remove takes away its
// name, after which nothing new can lead to it (an end it doesn't have then
// is gone for good); the stream goes with its last end. The end of the
// program that made it does the same.
constexpr std::string_view STREAMS = "streams";
constexpr std::uint32_t STREAM_SIZE = 64 * 1024;
constexpr std::uint32_t STREAM_PIECE = 4096;
constexpr std::uint32_t MOST_STREAMS = 32;
constexpr std::uint32_t STREAM_NAME = 32;	// the longest name, without "streams/"
constexpr std::uint32_t NOT_YET = 0xFFFFFFFE;

enum class StreamEnd : std::uint32_t {
	READER = 0,
	WRITER = 1,
};
// fs::connect(path, end) -> whether path is a stream of the calling
// program's family, which has one more such end now. Once its name is
// removed, only an end the calling program holds (fs::hold) can still be
// led on to a program it starts: a copy (fork) hands its end of a pipe
// on as exec would, also after the maker let go of the name.
// fs::disconnect(path, end): one fewer. They change memory only. For the
// module channels; modules only. (end: a StreamEnd as a number.)
[[nodiscard]] bool connect(std::string_view path, std::uint32_t end);
void disconnect(std::string_view path, std::uint32_t end);

// fs::hold(path, end) -> whether the calling program holds one more such end
// of the stream at path now (of its family, its name not removed), counted
// as connect counts. fs::let_go(path, end) gives one back; the ones left go
// back when the program ends, however it ends. A copy of the program (fork,
// fs::inherit) holds what its original held. For a program's own
// descriptors that are ends of a stream (libposix's pipes, after a fork:
// both copies have the ends). At most MOST_HOLDS in the whole system.
// (end: a StreamEnd as a number.)
constexpr std::uint32_t MOST_HOLDS = 64;
[[nodiscard]] bool hold(std::string_view path, std::uint32_t end);
void let_go(std::string_view path, std::uint32_t end);

// fs::exists(path) -> whether path names a file or a directory ("" is the
// root, which always exists)
[[nodiscard]] bool exists(std::string_view path);

// fs::size(path) -> the file's size in bytes, NO_SIZE if there's no such file
std::uint64_t size(std::string_view path);

// fs::read(path, offset, buffer) -> how many bytes of the file from offset
// were read into buffer: up to buffer.size(), fewer at the end of the
// file, 0 from its end on, at most MOST_AT_ONCE; FAILED if there is no
// such file or reading fails. Stateless (like POSIX pread): no open or close, every call finds
// the file by its path.
std::uint32_t read(std::string_view path, std::uint64_t offset, std::span<char> buffer);

// fs::write(path, offset, data) -> how many bytes of data were written into
// the file from offset. Writing past the size makes the file grow: a QOS
// file is one run of sectors: it takes the sectors after it if they are
// free, else moves to a free run; fewer bytes are written when there is
// no room (up to the end of its last sector; a file on FAT ends below 4GB)
// or data is more than MOST_AT_ONCE; FAILED if there is no such
// file, offset is past its size (no holes), it is a core file (QCore,
// QCore2, QKernel) or the disk fails. When it returns, the data and the
// new size are on the medium (the data written first), on an ext4 volume
// within about a second (commit_all). Stateless like read().
std::uint32_t write(std::string_view path, std::uint64_t offset, std::span<const char> data);

// fs::create(path) -> whether a new empty file was made at path (its
// directory must exist, nothing by that name may), not executable. Names:
// on the QOS format up to 12 characters; on FAT long names too.
[[nodiscard]] bool create(std::string_view path);

// fs::create_for(path, clearance) -> create, but the new file requires
// this clearance to change instead of the caller's own: the caller's or a
// higher number (else false). Only the QOS format keeps it. For a module
// that replaces a file for whoever calls it, and leaves it to the same ones
// to change. Modules only.
[[nodiscard]] bool create_for(std::string_view path, std::uint32_t clearance);

// fs::make_directory(path) -> whether a new empty directory was made at
// path (its parent must exist, nothing by that name may). On FAT any
// depth, names as for create (a long name where it doesn't fit 8.3); on
// the QOS format in the root only ("name", up to 14 characters; at most
// 25 directories), not under a directory; a layer: only the data
// partition's (FAT) makes them, tmp, proc and dev refuse.
[[nodiscard]] bool make_directory(std::string_view path);

// fs::truncate(path, size) -> whether the file at path is now size bytes
// long, cut if it was longer (equal: nothing changes); its entry stays
// (clearance, flags), only its size changes (to make it longer, write). Not a
// core file. What libposix's O_TRUNC and ftruncate use.
[[nodiscard]] bool truncate(std::string_view path, std::uint64_t size);

// fs::remove(path) -> whether the file at path (not a core file), or the
// empty directory there, was deleted.
bool remove(std::string_view path);

// fs::rename(from, to) -> whether the file at from (not a core file) is
// now at to: another name, another directory, or both; its data stays
// where it is. On a FAT volume a directory too, with what is in it (its
// ".." then names its new directory; not into itself or a directory inside
// it); not on QOS's own. What is at to is replaced: a file by a file, an
// empty directory by a directory (never a core file); to's directory must
// exist. Names as for create (above).
// Moving to another directory writes the new entry before it removes the
// old one: cut short, the file is in both.
[[nodiscard]] bool rename(std::string_view from, std::string_view to);

// Entry::flags
constexpr std::uint32_t EXECUTABLE = 1u << 0;	// a program that may be run
// A core file: the QOS format's boot files (QCore, QCore2, QKernel); never
// written, removed or renamed through fs, its flags not changed; only
// QKernel is replaced, whole, by fs::replace_kernel
constexpr std::uint32_t CORE = 1u << 1;
// A ring 0 module QKernel may load: the QOS format's ATTR_MODULE (every
// file of mods/), FAT's attribute SYSTEM
constexpr std::uint32_t MODULE = 1u << 2;

// What a volume is (fs::space)
enum class VolumeKind : std::uint32_t {
	QOS = 0,	// the QOS file system
	FAT16 = 1,
	FAT32 = 2,
	MEMORY = 3,	// the memory layer (tmp): the caller's room
	PROGRAM = 4,	// the program layer (proc): nothing stored
	DEVICES = 5,	// the device layer (dev): nothing stored
	EMPTY = 6,	// a removable disk (add_disk) with no volume in it
	EXT4 = 7,
};

struct Space {
	VolumeKind kind;
	std::uint32_t unit;	// bytes per unit: a sector, a cluster, or 1
	std::uint64_t total;	// units in all
	std::uint64_t free;	// units free
};
static_assert(sizeof(Space) == 24);

// fs::space(path, out) -> the volume path is on (the root's for "", a
// mount point's for its name): its kind, size and free room, out exactly
// sizeof(Space) bytes; false if nothing is at path. Counting a FAT
// volume's free clusters reads its whole FAT. Call the overload below.
[[nodiscard]] bool space(std::string_view path, std::span<char> out);

[[nodiscard]] inline bool space(const std::string_view path, Space &space)
{
	return fs::space(path, std::span<char>{reinterpret_cast<char *>(&space), sizeof(space)});
}

// fs::mount_point(index, out, name) -> the caller's mount point index
// (from 0: its own, then the ones of every program, as the root lists them
// after the disk's entries) as a directory Entry (out exactly
// sizeof(Entry)), its name into name as fs::entry does; false past the
// last. Call an overload below.
[[nodiscard]] bool mount_point(std::uint32_t index, std::span<char> out, std::span<char> name);

// Where the root's file system is (fs::root)
enum class RootKind : std::uint32_t {
	QOS_DISK = 0,	// the QOS file system on an ATA disk
	QOS_MEMORY = 1,	// the QOS file system of a boot disk in memory (memdisk): no ATA disk
	FAT_DISK = 2,	// a FAT volume on another ATA disk, serving every path (the test mode, Docs/Fat32.md)
};

struct Root {
	RootKind kind;
	std::uint32_t disk;		// the module ata's number of its disk (not for QOS_MEMORY)
	std::uint32_t first_sector;	// on that disk
	std::uint32_t sectors;		// how far it reaches from there: the QOS format at most 65536
};
static_assert(sizeof(Root) == 16);

// fs::root(out) -> where the root's file system is, out exactly
// sizeof(Root) bytes: a partition that overlaps its sectors on its disk
// holds the root (bin/partitions marks it). Call the overload below.
[[nodiscard]] bool root(std::span<char> out);

[[nodiscard]] inline bool root(Root &root)
{
	return fs::root(std::span<char>{reinterpret_cast<char *>(&root), sizeof(root)});
}

// fs::root_sectors(lba, out) -> whether out.size() / 512 sectors of
// the root's QOS file system, from its sector lba (its sector 0: the boot
// sector), were copied into out, raw: from the boot disk in memory
// (memdisk) or the ATA disk it is on, as fs::root says (Root::sectors of
// them). False past them, for a size that isn't a whole number of sectors,
// and in the FAT test mode. For copying the running QOS onto a disk (an
// installer on a CD: sbin/installer). Daemons and up (clearances 0-2).
[[nodiscard]] bool root_sectors(std::uint32_t lba, std::span<char> out);

// What fs::replace_kernel did
enum class KernelReplacement : std::uint32_t {
	REPLACED = 0,		// on the disk: used from the next boot
	TOO_BIG = 1,		// empty, or more than KERNEL_MAX_SIZE
	NO_ROOM = 2,		// no free run of the sectors it needs on the QOS volume
	IN_MEMORY = 3,		// booted from a disk in memory (memdisk): nothing to write to
	NOT_QOS_ROOT = 4,	// the root is a FAT volume (the test mode): stage 2 doesn't read that
	NO_KERNEL = 5,		// the root has no core file QKernel
	NOT_WRITTEN = 6,	// writing the new run failed: the old QKernel holds
	READS_BACK_DIFFERENTLY = 7,	// the new run isn't what was written: the old QKernel holds
	SWITCH_FAILED = 8,	// the root table's write failed: the old QKernel or the new one, each whole
};

// What stage 2 loads at 1MB: below the boot files at 2MB
constexpr std::uint32_t KERNEL_MAX_SIZE = 1024 * 1024;

// fs::replace_kernel(image) -> the core file QKernel of the root's QOS
// file system replaced by image, crash-safely: image goes into free
// sectors, is put on the medium and read back, then QKernel's root table
// entry is switched to it in one sector write (a cut before that leaves
// the old QKernel, after it the new one, whole); the old sectors are free
// from then on. The running QKernel stays: the new one is used from the
// next boot. Only QKernel (stage 2 finds it by name; QCore and QCore2 are
// found by their sectors and never move). Nothing checks what image is:
// the caller checks its signature (sbin/update, Docs/Signing.md), and its
// .bss end (below 2MB) was checked when it was linked. Clearances 0-1.
[[nodiscard]] KernelReplacement replace_kernel(std::span<const char> image);

// A file's clearance (Entry::clearance, Docs/FileSys.txt): a program of clearance c
// (programs::clearance) may write, remove, rename and set the flags of only
// the files of clearance c and higher; reading is open to all, and a file it
// creates gets its clearance. Creating, removing and renaming also need the
// directory (both directories for a rename) to be of clearance c or higher;
// under a mount point the layer decides. Only clearances 0 and 1 may set
// MODULE (and QKernel loads only modules of those clearances). The QOS format keeps the clearance in each entry
// (its directories: CLEARANCE_USERS). FAT has none: everything there is in
// CLEARANCE_LOWEST (9), but an executable whose alias's extension is QX and a
// digit is in that clearance ("QX2": 2; intentionally off-spec,
// Docs/Fat32.md). A layer's files (tmp, proc, dev) are in CLEARANCE_LOWEST
// too, the caller's own. The kernel and modules on their own are
// CLEARANCE_SYSTEM (0): they may change everything.
constexpr std::uint32_t CLEARANCE_UNKNOWN = 0xFFFFFFFF;	// unused so far

// fs::set_flags(path, flags) -> whether the file at path (not a directory,
// not a CORE file) now has these Entry::flags (EXECUTABLE and MODULE: other
// bits are refused), as chmod sets permissions: a program written to the
// disk becomes one that may be run, a module one QKernel may load. On the
// QOS format its entry's attributes change. On FAT MODULE is the attribute
// SYSTEM, and EXECUTABLE is kept in the short name (alias), intentionally
// off-spec (Docs/Fat32.md, "Executable files"); /tmp keeps them per file.
// The layers under mount points that keep no flags (proc, dev) succeed only
// for the flags a file has.
[[nodiscard]] bool set_flags(std::string_view path, std::uint32_t flags);

// One entry of a directory, as fs::entry fills it. Its name comes apart,
// as long as it is (fs::entry's name)
struct Entry {
	Type type;
	std::uint32_t flags;		// EXECUTABLE, CORE, MODULE
	std::uint64_t size;		// in bytes; NO_SIZE for a directory
	std::uint32_t name_length;	// the whole name's length
	std::uint32_t clearance;		// its owning clearance (programs::CLEARANCE_SYSTEM ...; see below)
};
static_assert(sizeof(Entry) == 24);

// fs::entry(directory, index, entry, name) -> whether directory ("" is the
// root) has an entry index; if so, it is written into entry, which must be
// exactly sizeof(Entry) bytes, and its name into name, as much of it as
// fits (entry's name_length is the whole name's length: with less room,
// ask again with that much; the overloads with a std::string do).
// Entries are numbered from 0 and keep their order. False past the last
// entry or if there's no such directory. (Exported with byte spans, which
// the kernel checks the program may write; call it through an overload
// below.)
[[nodiscard]] bool entry(std::string_view directory, std::uint32_t index, std::span<char> entry, std::span<char> name);

[[nodiscard]] inline bool entry(const std::string_view directory, const std::uint32_t index, Entry &entry)
{
	return fs::entry(directory, index, std::span<char>{reinterpret_cast<char *>(&entry), sizeof(entry)}, {});
}

#if __STDC_HOSTED__
// The same with the whole name (Src/cpp/interfaces/fs.cpp)
[[nodiscard]] bool entry(std::string_view directory, std::uint32_t index, Entry &entry, std::string &name);
#endif

// fs::status(path, entry, name) -> whether path names something ("" is the
// root directory); if so, entry is filled as by fs::entry: type, size,
// flags, and the last part of the path as its name (into name as there).
// entry must be exactly sizeof(Entry) bytes. It looks the path up on the
// disk: ask once and keep the entry, for all that is needed of it.
// (Exported with byte spans; call it through an overload below.)
[[nodiscard]] bool status(std::string_view path, std::span<char> entry, std::span<char> name);

[[nodiscard]] inline bool status(const std::string_view path, Entry &entry)
{
	return fs::status(path, std::span<char>{reinterpret_cast<char *>(&entry), sizeof(entry)}, {});
}

#if __STDC_HOSTED__
// The same with the whole name (Src/cpp/interfaces/fs.cpp)
[[nodiscard]] bool status(std::string_view path, Entry &entry, std::string &name);
#endif

// fs::modified(path) -> when what path names (a link followed) was last
// written: seconds since 1970-01-01 UTC; 0 if nothing is there or its
// place keeps no times (QOS's own volume, the devices). FAT keeps them to
// the 2 seconds (in UTC: QOS has no time zone), /tmp to the second.
std::uint32_t modified(std::string_view path);

// Whose a file is and who may do what with it, as its volume has it for
// Unix (ext4): what the calling program makes there is its user's. fs goes by
// these there, by Unix's rules, but for programs of clearance 0 to 3, which may
// do all: that counts, not uid 0. Elsewhere it goes by Entry::clearance.
struct Ownership {
	std::uint32_t mode;	// the permission bits, 07777: rwxrwxrwx, and set-user, set-group and sticky
	std::uint32_t user;
	std::uint32_t group;
};
static_assert(sizeof(Ownership) == 12);

// fs::ownership(path, out) -> whether what path names (a link itself, as
// fs::status) has one; out, exactly sizeof(Ownership) bytes, is filled.
// False on volumes that keep none (QOS's own, FAT), and if nothing is there.
[[nodiscard]] bool ownership(std::string_view path, std::span<char> out);

[[nodiscard]] inline bool ownership(const std::string_view path, Ownership &ownership)
{
	return fs::ownership(path, std::span<char>{reinterpret_cast<char *>(&ownership), sizeof(ownership)});
}

constexpr std::uint32_t AS_IT_IS = 0xFFFFFFFF;	// set_ownership: this one stays

enum class OwnershipResult : std::uint32_t {
	DONE = 0,
	NOT_FOUND = 1,
	NOT_KEPT = 2,			// its volume keeps none (QOS's own, FAT)
	NOT_THE_CALLERS = 3,	// only clearance 0 to 3 and, but for giving it away, its owner may
	FAILED = 4,				// a read-only volume, or the disk
};

// fs::set_ownership(path, wanted) -> whether what path names (a link itself)
// has these now, each unless AS_IT_IS: exactly sizeof(Ownership) bytes. Clearance
// 0 to 3 may change all; a file's owner its mode, and its group to one of the
// owner's groups. A new owner takes the set-user and set-group bits off a file.
[[nodiscard]] OwnershipResult set_ownership(std::string_view path, std::span<const char> wanted);

[[nodiscard]] inline OwnershipResult set_ownership(const std::string_view path, const Ownership &wanted)
{
	return fs::set_ownership(path, std::span<const char>{reinterpret_cast<const char *>(&wanted), sizeof(wanted)});
}

// What a program may want of a file or directory, together
constexpr std::uint32_t MAY_READ = 4;		// a directory: list it
constexpr std::uint32_t MAY_WRITE = 2;		// a directory: make, remove and rename in it (with MAY_EXECUTE)
constexpr std::uint32_t MAY_EXECUTE = 1;	// a directory: go through it

enum class AccessResult : std::uint32_t {
	ALLOWED = 0,
	NOT_FOUND = 1,
	REFUSED = 2,	// also: a directory on the way isn't the program's to go through
};

// fs::access(path, wanted) -> whether the calling program may do all of
// wanted (0: only whether it is there and can be reached; the other functions
// answer a refusal as if nothing were there). To be asked when a file is
// opened: fs has no open files, so on ext4 its owner may read and write a file
// whatever its mode says, as a program that made it with mode 444 has to.
[[nodiscard]] AccessResult access(std::string_view path, std::uint32_t wanted);

[[nodiscard]] inline bool mount_point(const std::uint32_t index, Entry &entry)
{
	return fs::mount_point(index, std::span<char>{reinterpret_cast<char *>(&entry), sizeof(entry)}, {});
}

#if __STDC_HOSTED__
// The same with the whole name (Src/cpp/interfaces/fs.cpp)
[[nodiscard]] bool mount_point(std::uint32_t index, Entry &entry, std::string &name);
#endif

// ---- Layers (Docs/FsLayers.md) ----
//
// A program can mount layers: parts of its path space served from
// something else than the disk. Mounts are its own (other programs don't
// see them) and end with it. Under a mount point every function above asks
// the layer; everywhere else the disk. The root's listing
// (fs::entry("", ...)) shows the caller's mount points as directories,
// after the disk's entries.

// What a layer is
enum class Layer : std::uint32_t {
	MEMORY = 1,	// files in memory, the program's own, gone when it ends
			// (/tmp): files only, no directories inside; names up
			// to 255 bytes; its contents count against the
			// program's DATA limit (RLIMIT_DATA) with its heap
	PROGRAM = 2,	// the program itself, as links (/proc): directory
			// "self", in it "exe", a link to the program's file
			// ("/bin/ls"); nothing can be written
	DEVICES = 3,	// devices (/dev), the same for every program: null
			// (reads nothing, takes every write), zero (reads
			// zeroes, takes every write), urandom and random (read
			// random bytes from QKernel's module randomness; a read
			// fails if it has no seed; writes are taken and
			// dropped); nothing can be made
};

// fs::mount(point, layer) -> whether layer is now at point for the calling
// program: one name ("tmp"), not mounted there already, at most 8 per
// program. A file or directory of the disk at point is hidden while it is
// mounted. (Exported with the layer as a number; call it through the
// overload below.)
[[nodiscard]] bool mount(std::string_view point, std::uint32_t layer);

[[nodiscard]] inline bool mount(const std::string_view point, const Layer layer)
{
	return fs::mount(point, static_cast<std::uint32_t>(layer));
}

// fs::unmount(point) -> whether the calling program had a layer at point;
// it is gone, with everything in it
bool unmount(std::string_view point);

// fs::inherit(program, from) -> whether program has from's mounts now, with
// the same files in the memory layer (tmp), and holds the ends of streams
// from holds (fs::hold): for a copy of a program (QKernel, the system call
// COPY_PROGRAM). Modules only.
[[nodiscard]] bool inherit(std::uint32_t program, std::uint32_t from);

// fs::add_device(name, write) -> whether programs find a device of that name
// (at most 15 characters) in their device layer (/dev) from now on. write:
// the address of a function in ring 0
//   std::uint32_t write(std::uint32_t offset, const char *data, std::uint32_t size)
// called as the program that writes, giving how many bytes it took (as many
// as it likes; FAILED if none can be); reading gives nothing. For good, at
// most MOST_DEVICES. Modules only.
constexpr std::uint32_t MOST_DEVICES = 8;
[[nodiscard]] bool add_device(std::string_view name, std::uintptr_t write);

// fs::add_disk(disk) -> whether the files of a disk whose medium comes and
// goes (a card reader, a USB stick) are at "/NAME" for every program from now
// on: of the first FAT volume on what is in it, read only; an empty directory
// while nothing is. For good. Its functions are in ring 0, called on any
// processor by one caller at a time, and may rest (uptime::nap). Modules only.
struct DiskState {
	std::uint32_t medium;	// another number for each one put in, never 0
	std::uint32_t sectors;	// of 512 bytes
};
struct RemovableDisk {
	char name[16];		// ends with '\0'
	std::uintptr_t argument;	// for both:
	// Whether something is in it now, and what. Called at every use
	bool (*look)(std::uintptr_t argument, DiskState &state);
	// count sectors from lba on of that medium; false if it is gone
	bool (*read)(std::uintptr_t argument, std::uint32_t medium, std::uint32_t lba, std::uint32_t count, void *buffer);
};
[[nodiscard]] bool add_disk(std::span<const char> disk);

[[nodiscard]] inline bool add_disk(const RemovableDisk &disk)
{
	return fs::add_disk(std::span<const char>{reinterpret_cast<const char *>(&disk), sizeof(disk)});
}

// ---- Volumes of other partitions (Docs/PartitionedDisk.md, "More volumes") ----
//
// A FAT16, FAT32 or ext4 partition (Docs/Ext4.md) of any disk is mounted
// only when it is named, the data partition ("data") too:
// in MOUNTS_FILE, read when fs starts (only if the file is of clearance 3 or
// lower, else it is ignored, said on the screen), or by mount_volume while
// QOS runs (sbin/mount; not kept across a restart). Every such mount is
// every program's, at the top of the path space ("backup").
// A line of MOUNTS_FILE, and mount_volume's words, name the mount and then
// the partition by an id of its own, perhaps "read-only" after it:
//   backup guid 0FC63DAF-8483-4772-8E79-3D69D8477DE4   the GPT partition's unique GUID (not its type)
//   photos mbr 0x2C6709B7 2 read-only                    an MBR disk's signature and the partition's number
//   scratch disk 1 partition 2                           the module ata's disk number (as bin/partitions
//                                                        shows it; it depends on the port or position)
// A name: 1 to 15 letters, digits, '-' and '_', not one of the root's
// entries (bin, sbin, mods, etc, lib, ...) or of the layers (tmp, dev,
// proc, streams). Mounted sectors are claimed (ata::claim): sbin/fdisk
// and sbin/mkfs refuse to change them (ata::Change::MOUNTED).
constexpr std::string_view MOUNTS_FILE = "etc/mounts.conf";

enum class MountResult : std::uint32_t {
	DONE = 0,
	BAD_LINE = 1,		// not a name and a partition's id as above
	NAME_TAKEN = 2,		// a root entry or another mount has that name
	NO_SUCH_PARTITION = 3,
	AMBIGUOUS = 4,		// several disks have that MBR signature
	BEYOND_REACH = 5,	// it ends past sector 2^32 - 1 (fs reads the first 2^32 sectors of a disk)
	HOLDS_ROOT = 6,		// the root's file system is on it
	ALREADY_MOUNTED = 7,	// it, or a part of it, is mounted already
	NO_FILE_SYSTEM = 8,	// no FAT16, FAT32 or ext4 volume on it
	NOT_MOUNTED = 9,	// unmount_volume: no such mount
	STAYS = 10,		// unmount_volume: the streams, a removable disk, a layer
	NO_MEMORY = 11,
	NOT_SUPPORTED = 12,	// ext2, ext3, or ext4 with features fs doesn't know
	NEEDS_RECOVERY = 13,	// ext4 cut off in the middle of a commit: its journal must be replayed first (done at the mount, but not a read-only one)
	DAMAGED = 14,		// ext4 with a wrong checksum or an impossible layout
};

// fs::mount_volume(point, partition) -> the partition (its id and perhaps
// "read-only", the words after the name above) mounted at point for every
// program, at once. Programs of clearances 0 to 3 (programs::CLEARANCE_PRIVILEGED_USERS
// and up); a program of a higher clearance number that calls it is ended.
[[nodiscard]] MountResult mount_volume(std::string_view point, std::string_view partition);

// fs::unmount_volume(point) -> the volume of MOUNTS_FILE or mount_volume at
// point gone for every program, its claim given back. fs keeps no files
// open: the calls in it finish first, every later call on a path below it
// fails as for a path that doesn't exist. Clearances 0 to 3, as mount_volume.
[[nodiscard]] MountResult unmount_volume(std::string_view point);

// fs::commit_all() -> whether every change to a mounted volume so far is on
// its disk. An ext4 volume's reach it together, about a second after the
// first (all of them or, after a power cut, none); whoever stops the machine
// calls this first, then ata::flush_all. Clearances 0 to 3, as mount_volume.
[[nodiscard]] bool commit_all();

// How a volume came to be mounted (MountedVolume::origin)
enum class VolumeOrigin : std::uint32_t {
	// 0: before 2026-12-30, the data partition, mounted without being named
	CONFIG = 1,	// a line of MOUNTS_FILE
	COMMAND = 2,	// mount_volume (sbin/mount)
};
constexpr std::uint32_t VOLUME_READ_ONLY = 1u << 0;	// MountedVolume::flags

// The same layout in 32- and 64-bit code
struct MountedVolume {
	std::uint64_t first_sector;	// of its partition, on the disk
	std::uint64_t sectors;
	std::uint32_t disk;		// the module ata's number
	std::uint32_t partition;	// its number (ata::Partition::number)
	VolumeOrigin origin;
	VolumeKind kind;		// FAT16, FAT32 or EXT4
	std::uint32_t flags;		// VOLUME_READ_ONLY
	std::uint32_t name_length;	// of its mount point's name
	std::uint32_t id_length;	// of its id ("guid ...", "mbr 0x... N", "disk N partition M")
	std::uint32_t reserved;
};
static_assert(sizeof(MountedVolume) == 48);

// fs::mounted_volume(index, out, name, id) -> fills a MountedVolume about
// the index-th volume mounted on a partition (from 0; out
// exactly sizeof(MountedVolume)), its name and id copied into
// name and id as far as they reach (lengths in out); false past the last.
// Open to every program. Call the overload.
[[nodiscard]] bool mounted_volume(std::uint32_t index, std::span<char> out, std::span<char> name, std::span<char> id);
[[nodiscard]] inline bool mounted_volume(const std::uint32_t index, MountedVolume &volume, const std::span<char> name,
	const std::span<char> id)
{
	return fs::mounted_volume(index, std::span<char>{reinterpret_cast<char *>(&volume), sizeof(volume)}, name, id);
}

// fs::target(path, out) -> the length of the target of the link at path
// (the path it names: "/bin/ls"), which is copied into out (only
// out.size() bytes of it if it is longer, no '\0'); FAILED if path isn't
// a link (on the disk's file systems nothing is)
std::uint32_t target(std::string_view path, std::span<char> out);

// Links for every program, where the disk has nothing (Docs/FsLayers.md,
// "Links"): a line each in LINKS_FILE, the link's path and its target, both
// from the root ("etc/ssl data/etc/ssl"). fs follows them in a path, the
// last one where a call acts on what the path leads to (read, write,
// entry, ...); fs::status and fs::target give the link itself. The program
// ln writes the file.
constexpr std::string_view LINKS_FILE = "etc/links.conf";

// Links on volumes (Docs/FsLayers.md, "Links on volumes"): a FAT volume
// mounted for every program keeps links of its own, made by any program
// that may change the directory, in a hidden file at its root; they travel
// with the volume and are followed as the others. They act as symlinks on
// Linux: fs::remove removes the link, fs::rename moves it (a link at the new
// path replaced; one renamed over by a file goes), a directory renamed takes
// the links in it along and one with links in it isn't empty, fs::target
// gives the target as made: from the root ("/data/x") or from the link's
// directory ("../x/bin/y.js"). On ext4 they are the file system's own, the
// same to programs.
enum class LinkResult : std::uint32_t {
	MADE,
	EXISTS,		// something is at path, a link too
	NO_DIRECTORY,	// path's directory isn't there
	NOT_ON_VOLUME,	// path isn't on ext4 or a FAT volume mounted for every program
	BAD_TARGET,	// empty, or with a tab, a newline or '\0' in it
	REFUSED,	// the caller may not change the directory, or the volume can't be written
};

// fs::make_link(path, target) -> a link at path for target (which need not
// exist), as above
LinkResult make_link(std::string_view path, std::string_view target);

// fs::reload_links() -> how many links there are now, read again from
// LINKS_FILE (read at fs's start too); lines that can't be a link are said
// on the screen and left out
std::uint32_t reload_links();

// Local sockets: two-way byte streams between any two programs on this
// machine, no network involved (Src/modules/fs/local_sockets/), with
// the shared handles (qos/modules/sockets.h). A program listens on a name
// (fs::listen); another connects to it (fs::open_socket) and the first
// accepts the stream (fs::accept), learning which program and clearance is at
// the other end: whom it serves is its own choice. Each direction holds up
// to SOCKET_BUFFER bytes. No call waits: send, receive and accept say
// NOT_YET when nothing can be done now, and fs::wait_sockets waits for
// several at once, woken when one changes (the caller's core is free
// meanwhile). Handles are the calling program's; a copy of it
// (fs::inherit: COPY_PROGRAM) shares them, each closing its own. A handle
// closed (or its program ended) is gone for good: its number never
// reaches a later one. The other side then receives what is left and then
// the end (0), and send gives FAILED. Memory tokens, streams and
// listeners pass over a stream too (fs::send_passing, below).
//
//   sockets::Listener listener;	// fs::listen("display", listener) == 0
//   fs::Accepted accepted;		// fs::accept(listener, accepted) == 0: accepted.stream
//   sockets::Stream stream;		// fs::open_socket("display", stream) == 0
//   fs::send(stream, bytes); fs::receive(stream, buffer);
constexpr std::uint32_t SOCKET_BUFFER = 64 * 1024;

// Why listen, open_socket or accept failed (as the export returns it: + 1)
enum class SocketError : std::uint32_t {
	BAD_NAME,		// empty
	NAME_TAKEN,		// another listener has it
	NO_LISTENER,		// nobody listens on that name
	NOT_YOURS,		// not one of the caller's listeners
	NO_MEMORY,
};

// What accept gives: the new stream, and who is at its other end
struct Accepted {
	sockets::Stream stream;
	std::uint32_t program;	// its number (programs::current())
	std::uint32_t clearance;	// the clearance it runs with (programs::clearance)
};
static_assert(sizeof(Accepted) == 12);

// fs::listen(name, listener) -> 0 with the new listener (exactly its
// size), else a SocketError + 1. Names are any text, apart from files' and
// streams' names. Call the overload below.
[[nodiscard]] std::uint32_t listen(std::string_view name, std::span<char> listener);

[[nodiscard]] inline std::uint32_t listen(const std::string_view name, sockets::Listener &listener)
{
	return fs::listen(name, std::span<char>{reinterpret_cast<char *>(&listener), sizeof(listener)});
}

// fs::open_socket(name, stream) -> 0 with the new stream, connected to the
// listener of that name, else a SocketError + 1. The other side's accept
// takes it; what is sent before that waits for it.
[[nodiscard]] std::uint32_t open_socket(std::string_view name, std::span<char> stream);

[[nodiscard]] inline std::uint32_t open_socket(const std::string_view name, sockets::Stream &stream)
{
	return fs::open_socket(name, std::span<char>{reinterpret_cast<char *>(&stream), sizeof(stream)});
}

// fs::accept(listener, accepted) -> 0 with the oldest stream that came
// (exactly sizeof(Accepted) bytes), NOT_YET if none is waiting, else a
// SocketError + 1
[[nodiscard]] std::uint32_t accept(sockets::Listener listener, std::span<char> accepted);

[[nodiscard]] inline std::uint32_t accept(const sockets::Listener listener, Accepted &accepted)
{
	return fs::accept(listener, std::span<char>{reinterpret_cast<char *>(&accepted), sizeof(accepted)});
}

// fs::send(stream, data) -> how many bytes were taken (as many as there is
// room for), NOT_YET if there is none now, FAILED if stream isn't the
// caller's or the other side has closed
std::uint32_t send(sockets::Stream stream, std::span<const std::byte> data);

// fs::receive(stream, buffer) -> how many bytes came (the oldest first), 0
// at the end (the other side closed and all it sent is read), NOT_YET if
// nothing is there now, FAILED if stream isn't the caller's
std::uint32_t receive(sockets::Stream stream, std::span<std::byte> buffer);

// Passing things over a stream besides bytes (as SCM_RIGHTS): memory
// tokens (TOKEN, MAP_PAGES with a token: qos/abi/syscall.h) and the
// sender's own local streams and listeners. They ride on the first byte of
// the send that carries them and come out with it, in order with the
// bytes: a receive stops before a byte that carries some, and takes them
// with it. A plain fs::receive drops what it meets.
// - A memory token is carried as the number it is, with the size the
//   sender gives (MAP_PAGES maps a block whole, so the receiver needs it):
//   QKernel checks both when it is mapped. It isn't a reference: the block
//   lives while it is mapped.
// - A stream or listener is held while on its way (the sender may close
//   its own at once) and the receiver holds it then, under the same
//   number. Unreceived when the receiving side is closed, it is let go of.
//   A stream can't be passed over its own connection; a circle through
//   several (each only held by being on its way in the next) stays until
//   one of them is closed by a program that still holds it.
// Each takes PASSED_ROOM bytes of the ring's room.
enum class PassedKind : std::uint32_t {
	MEMORY = 0,
	STREAM = 1,
	LISTENER = 2,
};

struct Passed {
	PassedKind kind;
	std::uint32_t number;	// the token, or the Stream's or Listener's number
	std::uint32_t pages;	// a memory token: its block's size, as the sender says; for the others what the sender puts there (libposix: 1 for SOCK_SEQPACKET), fs leaves it alone
};
static_assert(sizeof(Passed) == 12);

constexpr std::uint32_t PASSED_ROOM = 16;

// What fs::send with passed things returns when one of them isn't the
// sender's to pass (a stream or listener it doesn't hold, a stream of the
// same connection, a kind unknown): nothing was sent
constexpr std::uint32_t NOT_PASSED = 0xFFFFFFFD;

// fs::send_passing(stream, data, passed) -> as fs::send, with passed (whole
// Passed entries) riding on data's first byte: NOT_YET unless there is room
// for all of them and one byte, 0 if data is empty (nothing passes),
// NOT_PASSED. Call the overload below.
std::uint32_t send_passing(sockets::Stream stream, std::span<const std::byte> data, std::span<const char> passed);

inline std::uint32_t send(const sockets::Stream stream, const std::span<const std::byte> data, const std::span<const Passed> passed)
{
	return fs::send_passing(stream, data, std::span<const char>{reinterpret_cast<const char *>(passed.data()), passed.size_bytes()});
}

// fs::receive_passing(stream, buffer, passed, count) -> as fs::receive; the
// things riding on the first byte it gives go into passed (whole Passed
// entries), and count (a std::uint32_t) is how many there were: more than
// fit means the rest were dropped. Call the overload below.
std::uint32_t receive_passing(sockets::Stream stream, std::span<std::byte> buffer, std::span<char> passed, std::span<char> count);

inline std::uint32_t receive(const sockets::Stream stream, const std::span<std::byte> buffer, const std::span<Passed> passed,
	std::uint32_t &count)
{
	return fs::receive_passing(stream, buffer, std::span<char>{reinterpret_cast<char *>(passed.data()), passed.size_bytes()},
		std::span<char>{reinterpret_cast<char *>(&count), sizeof(count)});
}

// Whether it was the caller's: it is gone for the caller (for a copy that
// shares it, still there)
bool close_socket(sockets::Stream stream);
bool close_listener(sockets::Listener listener);

// fs::wait_sockets(things, timeout_ms) -> how many of things (the caller's
// streams and listeners, and its events with Kind::EVENTS: sockets::WaitFor) are ready (their ready set), 0
// if timeout_ms passed first (0: only a look; sockets::NO_TIME_LIMIT: no
// limit). Call the overload below.
[[nodiscard]] std::uint32_t wait_sockets(std::span<char> things, std::uint32_t timeout_ms);

[[nodiscard]] inline std::uint32_t wait_sockets(const std::span<sockets::WaitFor> things, const std::uint32_t timeout_ms)
{
	return fs::wait_sockets(std::span<char>{reinterpret_cast<char *>(things.data()), things.size_bytes()}, timeout_ms);
}

// For a wait over several modules (netsockets::wait), modules only, between
// threads::prepare_wake and wait_for_wake:
// fs::watch_sockets(things) -> the calling flow is woken when one of things
// changes; how many of them are ready already (nothing is written to
// things), or sockets::NOT_WATCHED. fs::unwatch_sockets() takes it back, always.
[[nodiscard]] std::uint32_t watch_sockets(std::span<const char> things);
void unwatch_sockets();

// Advisory locks on byte ranges of files (Src/modules/fs/locks.cpp), for
// libposix's fcntl, flock and lockf: one table for every program. A lock
// belongs to an owner: the calling program (fs knows it, it isn't an
// argument) and an id the program chooses (libposix: 0 for its fcntl locks,
// the open file for flock's). Another owner's lock that overlaps conflicts
// if either is EXCLUSIVE; an owner's own locks never conflict with each
// other: a new one replaces them where it overlaps (merged with those of
// the same kind beside it, splitting one it lies inside), as POSIX's. A
// file is what the path leads to: links followed and the caller's mounts
// (a file in /tmp is its program's own), compared without regard to case;
// only regular files on fs's volumes and in the memory layer. Nothing is
// enforced: reading and writing ignore locks.
//
// Only wait_for_lock waits: woken whenever locks on the file are let go of
// (unlocked, made SHARED, a program's dropped when it ends), the caller's
// core free meanwhile. fs also publishes those on LOCKS_TOPIC (MERGE,
// programs may subscribe): kind LOCKS_RELEASED with the file's key, which
// the calls give in LockAnswer::key.
constexpr std::string_view LOCKS_TOPIC = "fs.locks";
constexpr std::uint32_t LOCKS_RELEASED = 1;

enum class LockKind : std::uint32_t {
	SHARED = 0,	// F_RDLCK, LOCK_SH
	EXCLUSIVE = 1,	// F_WRLCK, LOCK_EX
	UNLOCK = 2,	// F_UNLCK, LOCK_UN: the owner's locks in the range go
};

constexpr std::uint64_t TO_THE_END = 0;	// a length: up to every byte the file may ever have

struct alignas(8) LockRequest {
	std::uint64_t owner;	// the caller's own id for the owner
	std::uint64_t start;
	std::uint64_t length;	// TO_THE_END, else start + length at most 2^64 - 1
	LockKind kind;
	std::uint32_t reserved;	// 0
};
static_assert(sizeof(LockRequest) == 32);

enum class LockResult : std::uint32_t {
	DONE = 0,	// lock: done; test_lock: no other owner's lock is in the way
	BUSY = 1,	// another owner's lock is in the way: LockAnswer has it
	NOT_A_FILE = 2,	// nothing there, not a regular file, or not one fs locks (proc, dev)
	BAD_REQUEST = 3,	// a range past 2^64 - 1, a kind unknown, buffers of other sizes
};

struct alignas(8) LockAnswer {
	std::uint32_t key;	// the file's key on LOCKS_TOPIC (with every result but NOT_A_FILE and BAD_REQUEST)
	std::uint32_t program;	// BUSY: the program that holds the lock in the way
	std::uint64_t start;	// BUSY: its range
	std::uint64_t length;	// TO_THE_END: to the end
	LockKind kind;		// BUSY: SHARED or EXCLUSIVE
	std::uint32_t reserved;
};
static_assert(sizeof(LockAnswer) == 32);

// fs::lock(path, request, answer) -> takes (SHARED, EXCLUSIVE) or lets go
// of (UNLOCK) the range for the caller's owner request.owner, or BUSY if
// another owner's lock is in the way (nothing changed then: answer says
// which, the first found). Call the overload below.
[[nodiscard]] LockResult lock(std::string_view path, std::span<const char> request, std::span<char> answer);

[[nodiscard]] inline LockResult lock(const std::string_view path, const LockRequest &request, LockAnswer &answer)
{
	return fs::lock(path, std::span<const char>{reinterpret_cast<const char *>(&request), sizeof(request)},
		std::span<char>{reinterpret_cast<char *>(&answer), sizeof(answer)});
}

// fs::wait_for_lock(path, request, answer, timeout_ms) -> as fs::lock, but
// while another owner's lock is in the way it waits, up to timeout_ms
// (sockets::NO_TIME_LIMIT: no limit), and tries again whenever locks on the
// file are let go of; BUSY once the time is up. Call the overload below.
[[nodiscard]] LockResult wait_for_lock(std::string_view path, std::span<const char> request, std::span<char> answer,
	std::uint32_t timeout_ms);

[[nodiscard]] inline LockResult wait_for_lock(const std::string_view path, const LockRequest &request, LockAnswer &answer,
	const std::uint32_t timeout_ms)
{
	return fs::wait_for_lock(path, std::span<const char>{reinterpret_cast<const char *>(&request), sizeof(request)},
		std::span<char>{reinterpret_cast<char *>(&answer), sizeof(answer)}, timeout_ms);
}

// fs::test_lock(path, request, answer) -> whether request (SHARED or
// EXCLUSIVE) could be taken now: DONE, or BUSY with the lock in the way in
// answer (F_GETLK); nothing changes. Call the overload below.
[[nodiscard]] LockResult test_lock(std::string_view path, std::span<const char> request, std::span<char> answer);

[[nodiscard]] inline LockResult test_lock(const std::string_view path, const LockRequest &request, LockAnswer &answer)
{
	return fs::test_lock(path, std::span<const char>{reinterpret_cast<const char *>(&request), sizeof(request)},
		std::span<char>{reinterpret_cast<char *>(&answer), sizeof(answer)});
}

constexpr std::uint64_t EVERY_OWNER = 0xFFFFFFFFFFFFFFFF;	// release_locks: every id of the caller

// fs::release_locks(path, owner) -> how many of the caller's locks with id
// owner (EVERY_OWNER: any) on the file at path (empty: on every file) went;
// owner is a std::uint64_t. A program's locks also go when it ends. Call
// the overload below.
std::uint32_t release_locks(std::string_view path, std::span<const char> owner);

inline std::uint32_t release_locks(const std::string_view path, const std::uint64_t &owner)
{
	return fs::release_locks(path, std::span<const char>{reinterpret_cast<const char *>(&owner), sizeof(owner)});
}

} // namespace fs
