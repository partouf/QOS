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
#include "files/directory_descriptors.h"
#include "files/fifos.h"
#include "files/files.h"
#include "shared_memory.h"
#include "files/paths.h"
#include "terminal.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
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
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include "files/detail/file_kinds.h"
#include "files/detail/file_record.h"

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

namespace qos::posix::files::detail {

// umask's: of a new file's mode, only the execute bits it leaves mean
// something (fs::EXECUTABLE)
constinit mode_t creation_mask = 022;

// The path of an open file or directory, as POSIX calls take it (absolute);
// nothing with errno for other kinds (EINVAL) and what isn't open (EBADF)
std::optional<std::string> posix_path_of(const int fd)
{
	const auto *operations = descriptors::operations_of(fd);
	if (operations == &FILE_OPERATIONS) {
		return "/" + std::string{file_of(descriptors::open_file_of(fd)).path_view()};
	}
	if (const auto directory = directory_descriptors::path_of(fd)) {
		return "/" + std::string{*directory};
	}
	errno = operations == nullptr ? EBADF : EINVAL;
	return std::nullopt;
}

} // namespace qos::posix::files::detail

// A file made here (O_CREAT) is executable if mode, less umask's bits, has
// an execute bit, as POSIX makes a file with mode (scp and sftp uploads,
// compilers' output)
int open(const char *path, const int flags, ...)
{
	namespace detail = qos::posix::files::detail;
	namespace descriptors = qos::posix::descriptors;
	mode_t mode = 0;
	if ((flags & O_CREAT) != 0) {
		va_list arguments;
		va_start(arguments, flags);
		mode = static_cast<mode_t>(va_arg(arguments, int));
		va_end(arguments);
	}
	if (path == nullptr) {
		return descriptors::failed(EFAULT);
	}
	const auto followed = qos::posix::paths::follow(path);
	if (!followed) {
		return descriptors::failed(ELOOP);
	}
	const std::string_view name = followed->path;
	const auto &entry = followed->entry;	// nothing if there is no such file
	const int access = flags & O_ACCMODE;
	const bool can_write = access == O_WRONLY || access == O_RDWR;
	const bool is_root = name.empty() && path[0] != '\0';	// "/" and the like: fs's ""
	if (is_root || (entry && entry->type == fs::Type::DIRECTORY)) {	// a directory descriptor: read only
		return can_write ? descriptors::failed(EISDIR) : qos::posix::directory_descriptors::open(name);
	}
	if (name.empty()) {
		return descriptors::failed(ENOENT);
	}
	if ((flags & O_DIRECTORY) != 0) {
		return descriptors::failed(entry ? ENOTDIR : ENOENT);
	}
	if (entry && entry->type == fs::Type::STREAM) {
		return qos::posix::fifos::open(name, access, flags);	// as a named pipe
	}
	if (qos::posix::paths::is_in_streams(name)) {
		return descriptors::failed(ENXIO);	// made by fs::create only (no mkfifo)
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
	if (!exists && (mode & ~detail::creation_mask & (S_IXUSR | S_IXGRP | S_IXOTH)) != 0) {
		// a place that keeps no flags (a layer) makes the file all the same
		static_cast<void>(fs::set_flags(name, fs::EXECUTABLE));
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
	return detail::fill_status(*followed->entry, followed->path, status);
}

int unlink(const char *path)
{
	namespace detail = qos::posix::files::detail;
	if (path == nullptr) {
		return qos::posix::descriptors::failed(EFAULT);
	}
	const auto name = detail::fs_path(path);
	if (detail::move_open_away(name) || fs::remove(name)) {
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
	const auto place = detail::fs_path(path);
	if (!fs::status(place, entry)) {
		return qos::posix::descriptors::failed(ENOENT);
	}
	return detail::fill_status(entry, place, status);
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

namespace qos::posix::files::detail {

// chmod of a path as fs takes it (from the root, no leading '/')
int change_mode(const std::string &name, const mode_t mode)
{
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

} // namespace qos::posix::files::detail

// QOS keeps one permission, "executable" (fs::EXECUTABLE): any x bit of
// mode asks for it, none takes it away; the rest of mode means nothing
// here. A directory is accepted as it is.
int chmod(const char *path, const mode_t mode)
{
	namespace detail = qos::posix::files::detail;
	if (path == nullptr) {
		return qos::posix::descriptors::failed(EFAULT);
	}
	return detail::change_mode(detail::fs_path(path), mode);
}


// chmod of an open file's path (the standard streams have no flags: EINVAL)
int fchmod(const int fd, const mode_t mode)
{
	namespace descriptors = qos::posix::descriptors;
	const auto *operations = descriptors::operations_of(fd);
	if (operations != &qos::posix::files::FILE_OPERATIONS) {
		return descriptors::failed(operations == nullptr ? EBADF : EINVAL);
	}
	// the open file's path is as fs takes it already (from the root, no
	// leading '/'): not through chmod, which would read it from the
	// working directory
	const std::string path{qos::posix::files::detail::file_of(descriptors::open_file_of(fd)).path_view()};
	return qos::posix::files::detail::change_mode(path, mode);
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

// statvfs of an open file's or directory's path (other kinds: EINVAL)
int fstatvfs(const int fd, struct statvfs *status)
{
	const auto path = qos::posix::files::detail::posix_path_of(fd);
	return path ? statvfs(path->c_str(), status) : -1;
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
	const bool moves_directory = from_entry.type == fs::Type::DIRECTORY;
	if (!moves_directory && from_entry.type != fs::Type::REGULAR) {
		return qos::posix::descriptors::failed(ENOENT);
	}
	// a file over a file, a directory over an empty one (or nothing there)
	if (fs::Entry to_entry; fs::status(target, to_entry)) {
		const bool is_directory_there = to_entry.type == fs::Type::DIRECTORY;
		if (!moves_directory && is_directory_there) {
			return qos::posix::descriptors::failed(EISDIR);
		}
		if (moves_directory && !is_directory_there) {
			return qos::posix::descriptors::failed(ENOTDIR);
		}
		fs::Entry first;
		std::string name;
		if (moves_directory && source != target && fs::entry(target, 0, first, name)) {
			return qos::posix::descriptors::failed(ENOTEMPTY);
		}
	}
	if (qos::posix::paths::are_on_different_volumes(source, target)) {
		return qos::posix::descriptors::failed(EXDEV);
	}
	if (fs::rename(source, target)) {
		return 0;
	}
	// the source isn't the program's to change, or the target can't be made
	// there (a directory: only the memory layer, /tmp, renames one)
	if (moves_directory) {
		return qos::posix::descriptors::failed(EXDEV);
	}
	const bool may_take = from_entry.group >= qos::runtime::group();
	return qos::posix::descriptors::failed(may_take ? qos::posix::paths::why_not_made(target) : EACCES);
}

// QOS keeps no modes besides "executable" (chmod): of the mask only the
// execute bits count, for the files open makes
mode_t umask(const mode_t mask)
{
	auto &current = qos::posix::files::detail::creation_mask;
	const mode_t previous = current;
	current = mask & 0777;
	return previous;
}

// QOS's files have no owner (an owning group that follows the program that
// made them, which chown doesn't change; stat says root's, as getuid): any
// owner is accepted and nothing is changed, as Linux's FAT does with its
// "quiet" option, so tar and the like can unpack another machine's
// archives (the user's choice, 2026-12-23). Only for file systems without
// owners (QOS's own, FAT): one that has them (ext4, when QOS has it) must
// get full support, chown setting the owner for real.
int chown(const char *path, const uid_t, const gid_t)
{
	namespace descriptors = qos::posix::descriptors;
	if (path == nullptr) {
		return descriptors::failed(EFAULT);
	}
	const auto name = qos::posix::files::detail::fs_path(path);
	if (!name.empty() && !fs::exists(name)) {	// "": the root
		return descriptors::failed(ENOENT);
	}
	return 0;
}

int lchown(const char *path, const uid_t user, const gid_t group)
{
	return chown(path, user, group);
}

namespace qos::posix::files::detail {

// A link that could be made at made (existing: what link() would name
// again; nullptr for symlink()) isn't, since no file system of QOS stores
// links (FAT and the QOS format officially have none, Docs/FsLayers.md):
// what Linux checks first, then EPERM, as Linux answers for a file system
// without them
int refuse_link(const char *made, const char *existing)
{
	if (made == nullptr) {
		return qos::posix::descriptors::failed(EFAULT);
	}
	struct stat status;
	if (existing != nullptr && lstat(existing, &status) != 0) {
		return -1;	// lstat's errno: ENOENT, ENOTDIR
	}
	if (made[0] == '\0') {
		return qos::posix::descriptors::failed(ENOENT);
	}
	if (lstat(made, &status) == 0) {
		return qos::posix::descriptors::failed(EEXIST);
	}
	// its directory: there, and a directory
	const std::string_view path{made};
	const auto slash = path.find_last_of('/');
	const std::string directory = slash == std::string_view::npos ? "." : slash == 0 ? "/" : std::string{path.substr(0, slash)};
	if (stat(directory.c_str(), &status) != 0) {
		return -1;
	}
	if (!S_ISDIR(status.st_mode)) {
		return qos::posix::descriptors::failed(ENOTDIR);
	}
	return qos::posix::descriptors::failed(EPERM);
}

} // namespace qos::posix::files::detail

// No links on QOS's file systems: refused (linkat, symlinkat: at_functions.cpp)
int link(const char *existing, const char *made)
{
	if (existing == nullptr) {
		return qos::posix::descriptors::failed(EFAULT);
	}
	return qos::posix::files::detail::refuse_link(made, existing);
}

int symlink(const char *target, const char *made)
{
	if (target == nullptr) {
		return qos::posix::descriptors::failed(EFAULT);
	}
	if (target[0] == '\0') {
		return qos::posix::descriptors::failed(ENOENT);
	}
	return qos::posix::files::detail::refuse_link(made, nullptr);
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

// pathconf of an open file's or directory's path (other kinds: EINVAL), for the port
// libarchive (tar asks for transfer sizes and holes: EINVAL, it does without)
long fpathconf(const int fd, const int name)
{
	const auto path = qos::posix::files::detail::posix_path_of(fd);
	return path ? pathconf(path->c_str(), name) : -1;
}
