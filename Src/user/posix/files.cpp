// File descriptors under picolibc (third_party/picolibc: fopen, fread,
// remove, ... come down to these), on top of the module fs
// (qos/modules/fs.h). fs is stateless (every call names the path), so a
// descriptor is a path, a position and the mode it was opened in; picolibc
// buffers in front of it. 0, 1 and 2 are the runtime's standard streams.
//
// At most FOPEN_MAX files open at once (a table here, no heap). Paths as fs takes
// them: a leading '/' is dropped ("/etc/x" is "etc/x"); no working
// directory.
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include "qos/abi/limits.h"
#include "qos/modules/fs.h"
#include "qos/runtime/stream.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace qos::posix::files::detail {

constexpr int STANDARD_COUNT = 3;	// 0, 1, 2
constexpr int OPEN_MAX = STANDARD_COUNT + FOPEN_MAX;
static_assert(qos::limits::DEFAULTS.open_files.current == OPEN_MAX);
constexpr std::size_t MAX_PATH = 64;

struct Descriptor {
	bool is_open;
	bool can_read;
	bool can_write;
	bool append;	// every write at the end
	std::uint32_t position;
	std::uint32_t path_length;
	char path[MAX_PATH];

	std::string_view path_view() const { return {path, path_length}; }
};

constinit Descriptor descriptors[OPEN_MAX - STANDARD_COUNT];	// .bss: all closed

int failed(const int error)
{
	errno = error;
	return -1;
}

// The open file fd (not a standard one), nullptr if there is none
Descriptor *file_of(const int fd)
{
	if (fd < STANDARD_COUNT || fd >= OPEN_MAX) {
		return nullptr;
	}
	auto &descriptor = descriptors[fd - STANDARD_COUNT];
	return descriptor.is_open ? &descriptor : nullptr;
}

bool is_standard(const int fd)
{
	return fd >= 0 && fd < STANDARD_COUNT;
}

qos::runtime::stream::Stream &stream_of(const int fd)
{
	switch (fd) {
	case 0:
		return qos::runtime::stream::in();
	case 1:
		return qos::runtime::stream::out();
	default:
		return qos::runtime::stream::err();
	}
}

std::string_view fs_path(const char *path)
{
	std::string_view text{path};
	while (!text.empty() && text.front() == '/') {
		text.remove_prefix(1);
	}
	return text;
}

int fill_status(const fs::Entry &entry, struct stat *status)
{
	*status = {};
	const bool is_directory = entry.type == fs::Type::DIRECTORY;
	const bool is_executable = is_directory || (entry.flags & fs::EXECUTABLE) != 0;
	status->st_mode = (is_directory ? S_IFDIR : S_IFREG) | S_IRUSR | S_IRGRP | S_IROTH
		| (is_executable ? S_IXUSR | S_IXGRP | S_IXOTH : 0);
	status->st_size = entry.size == fs::NO_SIZE ? 0 : entry.size;
	status->st_nlink = 1;
	return 0;
}

} // namespace qos::posix::files::detail

int open(const char *path, const int flags, ...)
{
	namespace detail = qos::posix::files::detail;
	if (path == nullptr) {
		return detail::failed(EFAULT);
	}
	const auto name = detail::fs_path(path);
	if (name.empty()) {
		return detail::failed(ENOENT);
	}
	if (name.size() > detail::MAX_PATH) {
		return detail::failed(ENAMETOOLONG);
	}
	int fd = detail::STANDARD_COUNT;
	while (fd < detail::OPEN_MAX && detail::descriptors[fd - detail::STANDARD_COUNT].is_open) {
		++fd;
	}
	if (fd == detail::OPEN_MAX) {
		return detail::failed(EMFILE);
	}
	const int access = flags & O_ACCMODE;
	const bool can_write = access == O_WRONLY || access == O_RDWR;
	const auto type = fs::type(name);
	if (type == fs::Type::DIRECTORY) {
		return detail::failed(EISDIR);
	}
	const bool exists = type == fs::Type::REGULAR;
	if (!exists && (flags & O_CREAT) == 0) {
		return detail::failed(ENOENT);
	}
	if (exists && (flags & O_CREAT) != 0 && (flags & O_EXCL) != 0) {
		return detail::failed(EEXIST);
	}
	// O_TRUNC: fs can't truncate, so the file is made anew
	const bool truncate = exists && can_write && (flags & O_TRUNC) != 0;
	if ((truncate && !fs::remove(name)) || ((!exists || truncate) && !fs::create(name))) {
		return detail::failed(EACCES);
	}
	auto &descriptor = detail::descriptors[fd - detail::STANDARD_COUNT];
	descriptor = {};
	descriptor.is_open = true;
	descriptor.can_read = access == O_RDONLY || access == O_RDWR;
	descriptor.can_write = can_write;
	descriptor.append = (flags & O_APPEND) != 0;
	for (std::size_t i = 0; i < name.size(); ++i) {
		descriptor.path[i] = name[i];
	}
	descriptor.path_length = name.size();
	return fd;
}

int close(const int fd)
{
	namespace detail = qos::posix::files::detail;
	if (detail::is_standard(fd)) {
		return 0;	// they stay
	}
	auto *descriptor = detail::file_of(fd);
	if (descriptor == nullptr) {
		return detail::failed(EBADF);
	}
	descriptor->is_open = false;
	return 0;
}

ssize_t read(const int fd, void *data, const size_t count)
{
	namespace detail = qos::posix::files::detail;
	const std::span<char> into{static_cast<char *>(data), count};
	if (fd == 0) {
		return detail::stream_of(fd).read(into);
	}
	auto *descriptor = detail::file_of(fd);
	if (descriptor == nullptr || !descriptor->can_read) {
		return detail::failed(EBADF);
	}
	const auto got = fs::read(descriptor->path_view(), descriptor->position, into);
	if (got == fs::NO_SIZE) {
		return detail::failed(EIO);
	}
	descriptor->position += got;
	return got;
}

ssize_t write(const int fd, const void *data, const size_t count)
{
	namespace detail = qos::posix::files::detail;
	const std::span<const char> from{static_cast<const char *>(data), count};
	if (fd == 1 || fd == 2) {
		const auto written = detail::stream_of(fd).write(from);
		return written > 0 || count == 0 ? static_cast<ssize_t>(written) : detail::failed(EIO);
	}
	auto *descriptor = detail::file_of(fd);
	if (descriptor == nullptr || !descriptor->can_write) {
		return detail::failed(EBADF);
	}
	if (descriptor->append) {
		const auto size = fs::size(descriptor->path_view());
		if (size == fs::NO_SIZE) {
			return detail::failed(EIO);
		}
		descriptor->position = size;
	}
	const auto written = fs::write(descriptor->path_view(), descriptor->position, from);
	if (written == fs::NO_SIZE) {
		return detail::failed(EIO);
	}
	if (written == 0 && count > 0) {
		return detail::failed(ENOSPC);
	}
	descriptor->position += written;
	return written;
}

off_t lseek(const int fd, const off_t offset, const int whence)
{
	namespace detail = qos::posix::files::detail;
	if (detail::is_standard(fd)) {
		return detail::failed(ESPIPE);
	}
	auto *descriptor = detail::file_of(fd);
	if (descriptor == nullptr) {
		return detail::failed(EBADF);
	}
	std::int64_t base = 0;
	switch (whence) {
	case SEEK_SET:
		break;
	case SEEK_CUR:
		base = descriptor->position;
		break;
	case SEEK_END: {
		const auto size = fs::size(descriptor->path_view());
		if (size == fs::NO_SIZE) {
			return detail::failed(EIO);
		}
		base = size;
		break;
	}
	default:
		return detail::failed(EINVAL);
	}
	const std::int64_t position = base + offset;
	if (position < 0 || position > static_cast<std::int64_t>(fs::NO_SIZE - 1)) {
		return detail::failed(EINVAL);
	}
	descriptor->position = static_cast<std::uint32_t>(position);
	return static_cast<off_t>(position);
}

int isatty(const int fd)
{
	namespace detail = qos::posix::files::detail;
	if (detail::is_standard(fd)) {
		return 1;
	}
	detail::failed(detail::file_of(fd) == nullptr ? EBADF : ENOTTY);
	return 0;
}

int stat(const char *path, struct stat *status)
{
	namespace detail = qos::posix::files::detail;
	if (path == nullptr || status == nullptr) {
		return detail::failed(EFAULT);
	}
	fs::Entry entry;
	if (!fs::status(detail::fs_path(path), entry)) {
		return detail::failed(ENOENT);
	}
	return detail::fill_status(entry, status);
}

int fstat(const int fd, struct stat *status)
{
	namespace detail = qos::posix::files::detail;
	if (status == nullptr) {
		return detail::failed(EFAULT);
	}
	if (detail::is_standard(fd)) {
		*status = {};
		status->st_mode = S_IFCHR | S_IRUSR | S_IWUSR;
		return 0;
	}
	const auto *descriptor = detail::file_of(fd);
	if (descriptor == nullptr) {
		return detail::failed(EBADF);
	}
	fs::Entry entry;
	if (!fs::status(descriptor->path_view(), entry)) {
		return detail::failed(ENOENT);
	}
	return detail::fill_status(entry, status);
}

int unlink(const char *path)
{
	namespace detail = qos::posix::files::detail;
	if (path == nullptr) {
		return detail::failed(EFAULT);
	}
	return fs::remove(detail::fs_path(path)) ? 0 : detail::failed(ENOENT);
}

// F_GETFL / F_SETFL and F_GETFD / F_SETFD only: QOS has no non-blocking
// I/O and no exec, so the flags F_SETFL and F_SETFD would change
// (O_NONBLOCK, O_APPEND changed later, FD_CLOEXEC) are accepted and ignored
int fcntl(const int fd, const int request, ...)
{
	namespace detail = qos::posix::files::detail;
	const auto *descriptor = detail::file_of(fd);
	if (descriptor == nullptr && !detail::is_standard(fd)) {
		return detail::failed(EBADF);
	}
	switch (request) {
	case F_GETFL:
		if (descriptor == nullptr) {
			return fd == 0 ? O_RDONLY : O_WRONLY;
		}
		return (descriptor->can_read && descriptor->can_write ? O_RDWR
				: descriptor->can_write		       ? O_WRONLY
								       : O_RDONLY)
			| (descriptor->append ? O_APPEND : 0);
	case F_GETFD:
		return 0;
	case F_SETFL:
	case F_SETFD:
		return 0;
	default:
		return detail::failed(EINVAL);
	}
}

// No symbolic links: the same as stat
int lstat(const char *path, struct stat *status)
{
	return stat(path, status);
}

// QOS has no permissions to change (fs knows "executable", set by qosfs):
// accepted for a file that exists
int chmod(const char *path, mode_t)
{
	namespace detail = qos::posix::files::detail;
	if (path == nullptr) {
		return detail::failed(EFAULT);
	}
	return fs::exists(detail::fs_path(path)) ? 0 : detail::failed(ENOENT);
}

// On fs::rename: the entry moves, the data stays. Not for directories.
int rename(const char *from, const char *to)
{
	namespace detail = qos::posix::files::detail;
	if (from == nullptr || to == nullptr) {
		return detail::failed(EFAULT);
	}
	const auto source = detail::fs_path(from);
	const auto target = detail::fs_path(to);
	const auto type = fs::type(source);
	if (type != fs::Type::REGULAR) {
		return detail::failed(type == fs::Type::DIRECTORY ? EISDIR : ENOENT);
	}
	if (fs::type(target) == fs::Type::DIRECTORY) {
		return detail::failed(EISDIR);
	}
	return fs::rename(source, target) ? 0 : detail::failed(EACCES);
}
