// File descriptors under picolibc (third_party/picolibc: fopen, fread,
// remove, ... come down to these), on top of the module fs
// (qos/modules/fs.h), as two kinds of the descriptor table
// (descriptors.h): the standard streams 0, 1 and 2 (the runtime's) and
// files. fs is stateless (every call names the path), so a file is a path,
// a position and the mode it was opened in; picolibc buffers in front of
// it.
//
// At most FOPEN_MAX descriptors besides the standard ones (a table here, no
// heap). Paths as fs takes them (paths.h): a leading '/' is dropped
// ("/etc/x" is "etc/x"), a relative path is taken from the working
// directory.
#include "files/files.h"
#include "shared_memory.h"
#include "files/paths.h"
#include "terminal.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <limits.h>
#include <unistd.h>

#include "qos/modules/channels.h"
#include "qos/modules/fs.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace qos::posix::files::detail {

namespace descriptors = qos::posix::descriptors;

// st_blksize of a file, the size of stdio's buffer for it (picolibc's
// fstat-bufsiz): every fs::write flushes the disk, so few big ones
constexpr blksize_t FILE_BLOCK_SIZE = 16384;

struct File {
	bool can_read;
	bool can_write;
	bool append;	// every write at the end
	bool is_device;	// fs::Type::DEVICE (/dev/null): no size, no end to seek to
	std::uint32_t position;
	// as long as it is, on the heap (malloc: the table is zeroed .bss, used
	// before any constructor runs); given back when the record is used again
	char *path;
	std::size_t path_length;

	std::string_view path_view() const { return {path, path_length}; }
};

constinit File files[descriptors::DESCRIPTOR_COUNT];	// by open file; .bss

File &file_of(const descriptors::OpenFile file)
{
	return files[descriptors::index_of(file)];	// the table only dispatches open files of this kind here
}

qos::runtime::stream::Stream &stream_of(const descriptors::OpenFile file)
{
	switch (static_cast<int>(file)) {
	case 0:
		return qos::runtime::stream::in();
	case 1:
		return qos::runtime::stream::out();
	default:
		return qos::runtime::stream::err();
	}
}

std::string fs_path(const char *path)
{
	return qos::posix::paths::fs_path(path);
}

int fill_status(const fs::Entry &entry, struct stat *status)
{
	*status = {};
	const bool is_directory = entry.type == fs::Type::DIRECTORY;
	const bool is_executable = is_directory || (entry.flags & fs::EXECUTABLE) != 0;
	status->st_mode = (is_directory ? S_IFDIR : S_IFREG) | S_IRUSR | S_IRGRP | S_IROTH
		| (is_executable ? S_IXUSR | S_IXGRP | S_IXOTH : 0);
	if (entry.type == fs::Type::LINK) {
		status->st_mode = S_IFLNK | S_IRWXU | S_IRWXG | S_IRWXO;	// as Linux shows links; size: the target's length
	}
	if (entry.type == fs::Type::DEVICE) {
		status->st_mode = S_IFCHR | S_IRUSR | S_IWUSR | S_IRGRP | S_IWGRP | S_IROTH | S_IWOTH;	// as /dev/null on Linux
		status->st_blksize = FILE_BLOCK_SIZE;
	}
	if (entry.type == fs::Type::STREAM) {
		status->st_mode = S_IFIFO | S_IRUSR | S_IWUSR;
	}
	status->st_size = entry.size == fs::NO_SIZE ? 0 : entry.size;
	status->st_nlink = 1;
	status->st_blksize = is_directory ? 0 : FILE_BLOCK_SIZE;
	return 0;
}

// Whether a standard stream leads to a terminal
bool is_terminal(const descriptors::OpenFile number)
{
	return channels::terminal_of(static_cast<channels::Channel>(number)) != channels::NOT_A_TERMINAL;
}

// The standard streams: 0 reads, 1 and 2 write; the runtime's streams stay
// when their last descriptor is closed
ssize_t standard_read(const descriptors::OpenFile number, const std::span<char> into)
{
	if (static_cast<int>(number) != 0) {
		return descriptors::failed(EBADF);
	}
	const auto timing = terminal::input_timing();
	if (!timing.canonical && timing.minimum == 0) {	// VMIN 0: at most VTIME tenths, maybe nothing
		return static_cast<ssize_t>(channels::read_within(channels::IN, into, timing.tenths * 100u));
	}
	return stream_of(number).read(into);
}

ssize_t standard_write(const descriptors::OpenFile number, const std::span<const char> from)
{
	if (static_cast<int>(number) == 0) {
		return descriptors::failed(EBADF);
	}
	errno = 0;
	// through the stream's buffer, after what printing left in it, and out at
	// once: write promises no more than what has really gone
	auto &stream = stream_of(number);
	const bool is_out = stream.write(from) == from.size() && stream.flush();
	const auto written = is_out ? from.size() : 0;
	return written > 0 || from.empty() ? static_cast<ssize_t>(written) : descriptors::failed(errno == EPIPE ? EPIPE : EIO);
}

int standard_close(descriptors::OpenFile)
{
	return 0;
}

// A terminal, or else (a file, a stream of fs) something to read or write
// one byte after the other, as a pipe is: programs buffer more for those
int standard_status(const descriptors::OpenFile number, struct stat *status)
{
	*status = {};
	status->st_mode = (is_terminal(number) ? S_IFCHR : S_IFIFO) | S_IRUSR | S_IWUSR;
	return 0;
}

int standard_access_mode(const descriptors::OpenFile number)
{
	return static_cast<int>(number) == 0 ? O_RDONLY : O_WRONLY;
}

// Output is always ready; the standard input when its terminal has
// something (channels::available), always if it is a file
short standard_readiness(const descriptors::OpenFile number, const short events)
{
	if (static_cast<int>(number) != 0) {
		return static_cast<short>(events & POLLOUT);
	}
	const auto available = channels::available(channels::IN);
	return static_cast<short>(events & (available == channels::NO_MODES || available != 0 ? POLLIN : 0));
}

ssize_t file_read(const descriptors::OpenFile number, const std::span<char> into)
{
	auto &file = file_of(number);
	if (!file.can_read) {
		return descriptors::failed(EBADF);
	}
	const auto got = fs::read(file.path_view(), file.position, into);
	if (got == fs::NO_SIZE) {
		return descriptors::failed(EIO);
	}
	file.position += got;
	return got;
}

ssize_t file_write(const descriptors::OpenFile number, const std::span<const char> from)
{
	auto &file = file_of(number);
	if (!file.can_write) {
		return descriptors::failed(EBADF);
	}
	if (file.append && !file.is_device) {
		const auto size = fs::size(file.path_view());
		if (size == fs::NO_SIZE) {
			return descriptors::failed(EIO);
		}
		file.position = size;
	}
	const auto written = fs::write(file.path_view(), file.position, from);
	if (written == fs::NO_SIZE) {
		return descriptors::failed(EIO);
	}
	if (written == 0 && !from.empty()) {
		return descriptors::failed(ENOSPC);
	}
	file.position += written;
	return written;
}

int file_close(descriptors::OpenFile)
{
	return 0;
}

off_t file_seek(const descriptors::OpenFile number, const off_t offset, const int whence)
{
	auto &file = file_of(number);
	std::int64_t base = 0;
	switch (whence) {
	case SEEK_SET:
		break;
	case SEEK_CUR:
		base = file.position;
		break;
	case SEEK_END: {
		if (file.is_device) {
			break;	// a device has no end: as from its start
		}
		const auto size = fs::size(file.path_view());
		if (size == fs::NO_SIZE) {
			return descriptors::failed(EIO);
		}
		base = size;
		break;
	}
	default:
		return descriptors::failed(EINVAL);
	}
	const std::int64_t position = base + offset;
	if (position < 0 || position > static_cast<std::int64_t>(fs::NO_SIZE - 1)) {
		return descriptors::failed(EINVAL);
	}
	file.position = static_cast<std::uint32_t>(position);
	return static_cast<off_t>(position);
}

int file_status(const descriptors::OpenFile number, struct stat *status)
{
	fs::Entry entry;
	if (!fs::status(file_of(number).path_view(), entry)) {
		return descriptors::failed(ENOENT);
	}
	return fill_status(entry, status);
}

int file_access_mode(const descriptors::OpenFile number)
{
	const auto &file = file_of(number);
	return (file.can_read && file.can_write ? O_RDWR
			: file.can_write	    ? O_WRONLY
						    : O_RDONLY)
		| (file.append ? O_APPEND : 0);
}

// Files never wait
short file_readiness(descriptors::OpenFile, const short events)
{
	return static_cast<short>(events & (POLLIN | POLLOUT));
}

} // namespace qos::posix::files::detail

namespace qos::posix::files {

constinit const descriptors::Operations STANDARD_OPERATIONS{
	.read = detail::standard_read,
	.write = detail::standard_write,
	.close = detail::standard_close,
	.seek = nullptr,
	.status = detail::standard_status,
	.access_mode = detail::standard_access_mode,
	.readiness = detail::standard_readiness,
	.is_terminal = detail::is_terminal,
	.wait_on = nullptr,
};

constinit const descriptors::Operations FILE_OPERATIONS{
	.read = detail::file_read,
	.write = detail::file_write,
	.close = detail::file_close,
	.seek = detail::file_seek,
	.status = detail::file_status,
	.access_mode = detail::file_access_mode,
	.readiness = detail::file_readiness,
	.is_terminal = nullptr,
	.wait_on = nullptr,
};

Place place_of(const descriptors::OpenFile number)
{
	const auto &file = detail::file_of(number);
	return {file.path_view(), file.position, file.append, file.is_device};
}

} // namespace qos::posix::files

int open(const char *path, const int flags, ...)
{
	namespace detail = qos::posix::files::detail;
	namespace descriptors = qos::posix::descriptors;
	if (path == nullptr) {
		return descriptors::failed(EFAULT);
	}
	const auto followed = qos::posix::paths::follow(path);
	if (!followed) {
		return descriptors::failed(ELOOP);
	}
	const std::string_view name = followed->path;
	const auto &entry = followed->entry;	// nothing if there is no such file
	if (name.empty()) {
		return descriptors::failed(ENOENT);
	}
	const int access = flags & O_ACCMODE;
	const bool can_write = access == O_WRONLY || access == O_RDWR;
	if (entry && entry->type == fs::Type::DIRECTORY) {
		return descriptors::failed(EISDIR);
	}
	if ((entry && entry->type == fs::Type::STREAM) || qos::posix::paths::is_in_streams(name)) {
		return descriptors::failed(ENXIO);	// only as a standard stream (channels::connect_file)
	}
	const bool is_device = entry && entry->type == fs::Type::DEVICE;	// /dev/null: never made, never truncated
	const bool exists = is_device || (entry && entry->type == fs::Type::REGULAR);
	if (!exists && (flags & O_CREAT) == 0) {
		return descriptors::failed(ENOENT);
	}
	if (exists && (flags & O_CREAT) != 0 && (flags & O_EXCL) != 0) {
		return descriptors::failed(EEXIST);
	}
	// for writing only a file the program's group may change (fs.h: of its
	// group or a higher number, not a core file), as POSIX open checks
	if (can_write && exists && !is_device
		&& (entry->group < qos::runtime::group() || (entry->flags & fs::CORE) != 0)) {
		return descriptors::failed(EACCES);
	}
	const int fd = descriptors::allocate(qos::posix::files::FILE_OPERATIONS);
	if (fd < 0) {
		return fd;
	}
	// O_TRUNC: cut to 0 (fs::truncate: the file keeps its entry, its group)
	const bool truncate = exists && !is_device && can_write && (flags & O_TRUNC) != 0;
	if (truncate && !fs::truncate(name, 0)) {
		descriptors::release(fd);
		return descriptors::failed(EACCES);
	}
	if (!exists && !fs::create(name)) {
		descriptors::release(fd);
		return descriptors::failed(qos::posix::paths::why_not_made(name));
	}
	auto *const path_copy = static_cast<char *>(malloc(name.size() == 0 ? 1 : name.size()));
	if (path_copy == nullptr) {
		descriptors::release(fd);
		return descriptors::failed(ENOMEM);
	}
	memcpy(path_copy, name.data(), name.size());
	auto &file = detail::file_of(descriptors::open_file_of(fd));
	free(file.path);	// the record's last path
	file = {};
	file.can_read = access == O_RDONLY || access == O_RDWR;
	file.can_write = can_write;
	file.append = (flags & O_APPEND) != 0;
	file.is_device = is_device;
	file.path = path_copy;
	file.path_length = name.size();
	descriptors::set_nonblocking(descriptors::open_file_of(fd), (flags & O_NONBLOCK) != 0);
	return fd;
}

int stat(const char *path, struct stat *status)
{
	namespace detail = qos::posix::files::detail;
	if (path == nullptr || status == nullptr) {
		return qos::posix::descriptors::failed(EFAULT);
	}
	const auto followed = qos::posix::paths::follow(path);
	if (!followed) {
		return qos::posix::descriptors::failed(ELOOP);
	}
	if (!followed->entry) {
		return qos::posix::descriptors::failed(ENOENT);
	}
	return detail::fill_status(*followed->entry, status);
}

int unlink(const char *path)
{
	namespace detail = qos::posix::files::detail;
	if (path == nullptr) {
		return qos::posix::descriptors::failed(EFAULT);
	}
	const auto name = detail::fs_path(path);
	if (fs::remove(name)) {
		return 0;
	}
	return qos::posix::descriptors::failed(fs::exists(name) ? EACCES : ENOENT);	// there, but not the caller's to remove
}

// A longer file is filled with zeros at its end, a shorter one cut
// (fs::truncate: the file keeps its entry, its group)
int ftruncate(const int fd, const off_t length)
{
	namespace detail = qos::posix::files::detail;
	namespace descriptors = qos::posix::descriptors;
	if (descriptors::operations_of(fd) == &qos::posix::shared_memory::OPERATIONS) {
		return qos::posix::shared_memory::resize(fd, length);
	}
	if (descriptors::operations_of(fd) != &qos::posix::files::FILE_OPERATIONS) {
		return descriptors::failed(descriptors::operations_of(fd) == nullptr ? EBADF : EINVAL);
	}
	auto &file = detail::file_of(descriptors::open_file_of(fd));
	if (!file.can_write || length < 0) {
		return descriptors::failed(EINVAL);
	}
	const auto path = file.path_view();
	const auto size = fs::size(path);
	if (size == fs::NO_SIZE) {
		return descriptors::failed(EIO);
	}
	const auto wanted = static_cast<std::uint32_t>(length);
	if (wanted >= size) {
		const char zeros[256] = {};
		for (std::uint32_t at = size; at < wanted;) {
			const auto chunk = std::min<std::uint32_t>(sizeof(zeros), wanted - at);
			const auto written = fs::write(path, at, std::span<const char>{zeros, chunk});
			if (written == fs::NO_SIZE || written == 0) {
				return descriptors::failed(written == 0 ? ENOSPC : EIO);
			}
			at += written;
		}
		return 0;
	}
	return fs::truncate(path, wanted) ? 0 : descriptors::failed(EACCES);
}

// ftruncate on path, opened for writing for the moment
int truncate(const char *path, const off_t length)
{
	const int fd = open(path, O_WRONLY);
	if (fd < 0) {
		return -1;
	}
	const int result = ftruncate(fd, length);
	const int error = errno;
	close(fd);
	errno = error;
	return result;
}

// stat of the path itself: a link as a link (S_IFLNK), not followed
int lstat(const char *path, struct stat *status)
{
	namespace detail = qos::posix::files::detail;
	if (path == nullptr || status == nullptr) {
		return qos::posix::descriptors::failed(EFAULT);
	}
	fs::Entry entry;
	if (!fs::status(detail::fs_path(path), entry)) {
		return qos::posix::descriptors::failed(ENOENT);
	}
	return detail::fill_status(entry, status);
}

// A link's target (fs::target): links are in fs's layers (proc/self/exe);
// the disk's file systems have none, so anything else that exists is
// EINVAL. Cut at size, no '\0', as readlink is.
ssize_t readlink(const char *path, char *into, const size_t size)
{
	namespace detail = qos::posix::files::detail;
	if (path == nullptr || into == nullptr) {
		return qos::posix::descriptors::failed(EFAULT);
	}
	const auto name = detail::fs_path(path);
	fs::Entry entry;
	if (!fs::status(name, entry)) {
		return qos::posix::descriptors::failed(ENOENT);
	}
	const auto length = entry.type == fs::Type::LINK ? fs::target(name, std::span<char>{into, size}) : fs::NO_SIZE;
	if (length == fs::NO_SIZE) {
		return qos::posix::descriptors::failed(EINVAL);
	}
	return static_cast<ssize_t>(std::min<std::size_t>(length, size));
}

// QOS keeps one permission, "executable" (fs::EXECUTABLE): any x bit of
// mode asks for it, none takes it away; the rest of mode means nothing
// here. A directory is accepted as it is.
int chmod(const char *path, const mode_t mode)
{
	namespace detail = qos::posix::files::detail;
	if (path == nullptr) {
		return qos::posix::descriptors::failed(EFAULT);
	}
	const auto name = detail::fs_path(path);
	fs::Entry entry;
	if (!fs::status(name, entry)) {
		return qos::posix::descriptors::failed(ENOENT);
	}
	if (entry.type == fs::Type::DIRECTORY) {
		return 0;
	}
	// x bits only: the module flag stays as it is
	const std::uint32_t flags = (entry.flags & fs::MODULE) | ((mode & (S_IXUSR | S_IXGRP | S_IXOTH)) != 0 ? fs::EXECUTABLE : 0);
	return fs::set_flags(name, flags) ? 0 : qos::posix::descriptors::failed(EPERM);
}

// chmod of an open file's path (the standard streams have no flags: EINVAL)
int fchmod(const int fd, const mode_t mode)
{
	namespace descriptors = qos::posix::descriptors;
	const auto *operations = descriptors::operations_of(fd);
	if (operations != &qos::posix::files::FILE_OPERATIONS) {
		return descriptors::failed(operations == nullptr ? EBADF : EINVAL);
	}
	const std::string path{qos::posix::files::detail::file_of(descriptors::open_file_of(fd)).path_view()};
	return chmod(path.c_str(), mode);
}

// The volume path is on (fs::space): its units (sectors or clusters) as
// blocks; no inodes to count (f_files 0); names as the volume takes them
// (the QOS format 12 characters, FAT 255)
int statvfs(const char *__restrict path, struct statvfs *__restrict status)
{
	namespace descriptors = qos::posix::descriptors;
	if (path == nullptr || status == nullptr) {
		return descriptors::failed(EFAULT);
	}
	fs::Space space;
	if (!fs::space(qos::posix::paths::fs_path(path), space)) {
		return descriptors::failed(ENOENT);
	}
	*status = {};
	status->f_bsize = space.unit;
	status->f_frsize = space.unit;
	status->f_blocks = space.total;
	status->f_bfree = space.free;
	status->f_bavail = space.free;
	status->f_namemax = space.kind == fs::VolumeKind::QOS ? 12 : 255;
	return 0;
}

// statvfs of an open file's path (other kinds: EINVAL)
int fstatvfs(const int fd, struct statvfs *status)
{
	namespace descriptors = qos::posix::descriptors;
	const auto *operations = descriptors::operations_of(fd);
	if (operations != &qos::posix::files::FILE_OPERATIONS) {
		return descriptors::failed(operations == nullptr ? EBADF : EINVAL);
	}
	const std::string path{qos::posix::files::detail::file_of(descriptors::open_file_of(fd)).path_view()};
	return statvfs(path.c_str(), status);
}

// On fs::rename: the entry moves, the data stays. Not for directories.
int rename(const char *from, const char *to)
{
	namespace detail = qos::posix::files::detail;
	if (from == nullptr || to == nullptr) {
		return qos::posix::descriptors::failed(EFAULT);
	}
	const auto source = detail::fs_path(from);
	const auto target = detail::fs_path(to);
	fs::Entry from_entry;
	if (!fs::status(source, from_entry)) {
		return qos::posix::descriptors::failed(ENOENT);
	}
	if (from_entry.type != fs::Type::REGULAR) {
		return qos::posix::descriptors::failed(from_entry.type == fs::Type::DIRECTORY ? EISDIR : ENOENT);
	}
	if (fs::Entry to_entry; fs::status(target, to_entry) && to_entry.type == fs::Type::DIRECTORY) {
		return qos::posix::descriptors::failed(EISDIR);
	}
	if (qos::posix::paths::are_on_different_volumes(source, target)) {
		return qos::posix::descriptors::failed(EXDEV);
	}
	if (fs::rename(source, target)) {
		return 0;
	}
	// the source isn't the program's to change, or the target can't be made there
	const bool may_take = from_entry.group >= qos::runtime::group();
	return qos::posix::descriptors::failed(may_take ? qos::posix::paths::why_not_made(target) : EACCES);
}

// QOS keeps no modes besides "executable" (chmod): the mask is kept and
// reported, and changes nothing
mode_t umask(const mode_t mask)
{
	static mode_t current = 022;
	const mode_t previous = current;
	current = mask & 0777;
	return previous;
}

// Files have an owning group that follows the program that made them, no
// owner to give away: EPERM
int chown(const char *path, uid_t, gid_t)
{
	namespace descriptors = qos::posix::descriptors;
	if (path == nullptr) {
		return descriptors::failed(EFAULT);
	}
	return descriptors::failed(fs::exists(qos::posix::files::detail::fs_path(path)) ? EPERM : ENOENT);
}

int lchown(const char *path, const uid_t user, const gid_t group)
{
	return chown(path, user, group);
}

// The disk's file systems have no links (linkat, symlinkat: at_functions.cpp)
int link(const char *, const char *)
{
	return qos::posix::descriptors::failed(EPERM);
}

int symlink(const char *, const char *)
{
	return qos::posix::descriptors::failed(EPERM);
}

// What QOS's file systems allow: names up to 12 characters on the QOS
// format, 255 on FAT; paths PATH_MAX; no links; anything else EINVAL
long pathconf(const char *path, const int name)
{
	namespace descriptors = qos::posix::descriptors;
	if (path == nullptr) {
		return descriptors::failed(EFAULT);
	}
	fs::Space space;
	if (!fs::space(qos::posix::files::detail::fs_path(path), space)) {
		return descriptors::failed(ENOENT);
	}
	switch (name) {
	case _PC_NAME_MAX:
		return space.kind == fs::VolumeKind::QOS ? 12 : 255;
	case _PC_PATH_MAX:
		return PATH_MAX;
	case _PC_LINK_MAX:
		return 1;
	default:
		return descriptors::failed(EINVAL);
	}
}
