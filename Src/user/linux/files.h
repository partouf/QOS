// The Linux system calls for files. Each takes the registers as Linux has
// them and returns what Linux returns (minus an error number). A pointer
// that leads nowhere faults, as it would in the program itself: no EFAULT.
#pragma once

#include "framebuffer.h"
#include "../compat/posix/descriptors.h"
#include "../compat/posix/files/pipe_ends.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace linux_layer::files {

// Where Linux's directories of system libraries are for the programs:
// /lib, /lib64, /usr/lib, /usr/lib64 and /usr/share are those in it (a
// dynamic program's loader, /lib64/ld-linux-x86-64.so.2, the libraries it
// loads, terminfo, programs' data)
constexpr std::string_view LINUX_ROOT = "/data/linux";

// Before the first program starts: its working directory is the one this
// program has now. From then on that is the Linux program's own, as on
// Linux: QOS's is shared by the programs of an environment group
// (qos/modules/userenv.h), and its chdir mustn't move those.
void take_working_directory();
const std::string &working_directory();

// Where path is, for a program with that working directory (absolute; in
// LINUX_ROOT for the directories of system libraries)
std::string place_of(const char *path);

// The program's own path (absolute), which /proc/self/exe names (not bin/linux)
void set_program(const std::string &path);

// What exec closes: the descriptors opened or marked so (O_CLOEXEC, FD_CLOEXEC)
void close_for_exec();

// The path of the file that descriptor leads to; empty if it isn't one
// opened here (a standard stream as this program got it)
std::string path_behind(int descriptor);

// What a QOS program started in this one's place (exec) gets as its standard
// stream for descriptor (0 to 2): the path of the file it leads to, or the
// stream a pipe's end or a named pipe goes through (pipe_ends.h: a pipe's
// end goes into handed, for pipe_ends::hand_back after the start); an
// empty path: this program's own stream
qos::posix::pipe_ends::Placed stream_for_program(int descriptor, std::vector<qos::posix::descriptors::OpenFile> &handed);
std::optional<framebuffer::Screen> framebuffer_of(int descriptor);	// /dev/fb0 or /dev/fb1
bool is_memory(int descriptor);	// memfd_create's (libposix)

std::int32_t open_at(std::uint32_t directory, const char *path, std::uint32_t flags, std::uint32_t mode);
std::int32_t read_from(std::uint32_t descriptor, void *into, std::uintptr_t size);
// Written at the end if the file stood there when the program was copied:
// the copy and the original have each their own position, on Linux they
// share one
std::int32_t write_to(std::uint32_t descriptor, const void *from, std::uintptr_t size);
std::int32_t write_parts(std::uint32_t descriptor, const void *parts, std::uint32_t count);	// writev
// preadv, pwritev and their 2 forms: count parts (struct iovec) at offset;
// -1 (only with flags_allowed, the 2 forms): at the descriptor's position,
// as readv and writev, sockets too. Flags (RWF_*): HIPRI and NOWAIT are
// hints (taken, nothing changes), DSYNC and SYNC have the write on the disk
// before the answer (fsync), APPEND and others: EOPNOTSUPP
std::int32_t read_parts_at(std::uint32_t descriptor, const void *parts, std::uint32_t count, std::int64_t offset,
	std::uint32_t flags, bool flags_allowed);
std::int32_t write_parts_at(std::uint32_t descriptor, const void *parts, std::uint32_t count, std::int64_t offset,
	std::uint32_t flags, bool flags_allowed);
std::int32_t read_at(std::uint32_t descriptor, void *into, std::uintptr_t size, std::int64_t offset);	// pread64
std::int32_t write_at(std::uint32_t descriptor, const void *from, std::uintptr_t size, std::int64_t offset);	// pwrite64

// Before the program is copied: the files that stand at their ends noted
void prepare_for_copy();

std::int32_t close_one(std::uint32_t descriptor);
// close_range: the open descriptors from first to last closed, or with
// CLOSE_RANGE_CLOEXEC marked close-on-exec; CLOSE_RANGE_UNSHARE changes
// nothing (no other program shares this table)
std::int32_t close_range(std::uint32_t first, std::uint32_t last, std::uint32_t flags);
std::int32_t duplicate(std::uint32_t descriptor);	// dup
std::int32_t duplicate_to(std::uint32_t descriptor, std::uint32_t target, bool closes_on_exec);	// dup2, dup3
std::int64_t seek(std::uint32_t descriptor, std::int64_t offset, std::uint32_t whence);
std::int32_t seek_far(std::uint32_t descriptor, std::uint32_t offset_high, std::uint32_t offset_low, std::int64_t *result,
	std::uint32_t whence);	// _llseek
std::int32_t read_link_at(std::uint32_t directory, const char *path, char *into, std::uint32_t size);
std::int32_t access_at(std::uint32_t directory, const char *path, std::uint32_t mode);
std::int32_t make_directory_at(std::uint32_t directory, const char *path, std::uint32_t mode);
std::int32_t rename_at(std::uint32_t from_directory, const char *from, std::uint32_t to_directory, const char *to);
// linkat, for libposix's answer: no file system of QOS has hard links
std::int32_t link_at(std::uint32_t from_directory, const char *from, std::uint32_t to_directory, const char *to, std::uint32_t flags);
std::int32_t make_link_at(const char *target, std::uint32_t directory, const char *path);	// symlinkat: target kept as written
std::int32_t remove_at(std::uint32_t directory, const char *path, std::uint32_t flags);	// unlinkat
// fchownat, or fchown with path nullptr
std::int32_t change_owner_at(std::uint32_t directory, const char *path, std::uint32_t user, std::uint32_t group, std::uint32_t flags);
std::int32_t change_mode_at(std::uint32_t directory, const char *path, std::uint32_t mode);
std::int32_t touch_at(std::uint32_t directory, const char *path);	// utimensat: QOS keeps no times; path nullptr: directory's file itself
std::int32_t truncate(const char *path, std::uint64_t size);
std::int32_t truncate(std::uint32_t descriptor, std::uint64_t size);
// fallocate: mode 0 only (the file at least offset + length long; QOS's
// files have no holes to fill)
std::int32_t allocate(std::uint32_t descriptor, std::uint32_t mode, std::int64_t offset, std::int64_t length);
std::int32_t control(std::uint32_t descriptor, std::uint32_t command, std::uint32_t argument);	// fcntl64
std::int32_t make_pipe(std::int32_t *ends, std::uint32_t flags);
// memfd_create: memory shared with the programs it is passed to (libposix's)
std::int32_t make_memory(const char *name, std::uint32_t flags);	// pipe2: within the program, reading an empty one is EAGAIN
std::int32_t working_directory(char *into, std::uint32_t size);	// getcwd
std::int32_t change_directory(const char *path);
std::int32_t change_directory(std::uint32_t descriptor);	// fchdir
std::int32_t device_control(std::uint32_t descriptor, std::uint32_t request, void *argument);	// ioctl

// Linux's struct statx; only what QOS knows is filled in, and said so in mask
struct Statx {
	std::uint32_t mask, block_size;
	std::uint64_t attributes;
	std::uint32_t links, user, group;
	std::uint16_t mode, reserved_1;
	std::uint64_t inode, size, blocks, attributes_mask;
	struct Time {
		std::int64_t seconds;
		std::uint32_t nanoseconds;
		std::int32_t reserved;
	} accessed, born, changed, modified;
	std::uint32_t device_major, device_minor, on_device_major, on_device_minor;
	std::uint64_t rest[14];
};
static_assert(sizeof(Statx) == 256);
std::int32_t status_at(std::uint32_t directory, const char *path, std::uint32_t flags, Statx &into);

#if defined(__x86_64__)
// Linux's struct stat of a 64-bit program (stat, fstat, lstat,
// newfstatat): what statx gives, in its places
struct Stat {
	std::uint64_t device, inode, links;
	std::uint32_t mode, user, group, reserved_1;
	std::uint64_t represented_device;
	std::int64_t size, block_size, blocks;
	struct Time {
		std::int64_t seconds, nanoseconds;
	} accessed, modified, changed;
	std::int64_t reserved_2[3];
};
static_assert(sizeof(Stat) == 144);
std::int32_t status_at(std::uint32_t directory, const char *path, std::uint32_t flags, Stat &into);

// Linux's struct statfs of a 64-bit program (statfs, fstatfs): the file
// system a path or descriptor is on, from fs::space (its kind, unit, size
// and free room), with Linux's magic number for the kind (QOS's own format
// has none: FILE_SYSTEM_QOS). Each call is said on standard error (what
// was asked about, what it is), to see why a program asks.
struct FileSystemStatus {
	std::int64_t type, block_size;
	std::uint64_t blocks, blocks_free, blocks_available, files, files_free;
	std::int32_t id[2];
	std::int64_t name_length, fragment_size, flags, spare[4];
};
static_assert(sizeof(FileSystemStatus) == 120);
constexpr std::int64_t FILE_SYSTEM_QOS = 0x514F53;	// "QOS"
std::int32_t file_system_of(const char *path, FileSystemStatus &into);
std::int32_t file_system_of(std::uint32_t descriptor, FileSystemStatus &into);
#endif

} // namespace linux_layer::files
