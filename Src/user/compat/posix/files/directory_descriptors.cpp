// Directory descriptors (see directory_descriptors.h): each open one keeps
// its directory's path, as fs takes it.
#include "files/directory_descriptors.h"
#include "files/detail/file_record.h"
#include "per_file.h"

#include "qos/modules/fs.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <cstddef>
#include <span>

namespace qos::posix::directory_descriptors::detail {

struct Directory {
	char *path;	// its own copy; nullptr for the root ("")
	std::size_t path_length;
};

constinit PerFile<Directory> directories;

Directory &of(const descriptors::OpenFile file)
{
	return directories[descriptors::index_of(file)];
}

std::string_view path_of(const Directory &directory)
{
	return {directory.path, directory.path_length};
}

ssize_t directory_read(descriptors::OpenFile, std::span<char>)
{
	return descriptors::failed(EISDIR);
}

ssize_t directory_write(descriptors::OpenFile, std::span<const char>)
{
	return descriptors::failed(EBADF);	// opened for reading only
}

int directory_close(const descriptors::OpenFile file)
{
	auto &directory = of(file);
	free(directory.path);
	directory = {};
	return 0;
}

int directory_status(const descriptors::OpenFile file, struct stat *status)
{
	const auto path = path_of(of(file));
	fs::Entry entry{};
	if (path.empty()) {	// the root has no entry of its own
		entry.type = fs::Type::DIRECTORY;
	} else if (!fs::status(path, entry)) {
		return descriptors::failed(ENOENT);	// gone since
	}
	return qos::posix::files::detail::fill_status(entry, path, status);
}

int directory_mode(descriptors::OpenFile)
{
	return O_RDONLY;
}

short directory_readiness(descriptors::OpenFile, const short events)
{
	return static_cast<short>(events & (POLLIN | POLLOUT));
}

} // namespace qos::posix::directory_descriptors::detail

namespace qos::posix::directory_descriptors {

constinit const descriptors::Operations OPERATIONS{
	.read = detail::directory_read,
	.write = detail::directory_write,
	.close = detail::directory_close,
	.seek = nullptr,
	.status = detail::directory_status,
	.access_mode = detail::directory_mode,
	.readiness = detail::directory_readiness,
	.is_terminal = nullptr,
	.wait_on = nullptr,
};

int open(const std::string_view path)
{
	char *path_copy = nullptr;
	if (!path.empty()) {
		path_copy = static_cast<char *>(malloc(path.size()));
		if (path_copy == nullptr) {
			return descriptors::failed(ENOMEM);
		}
		memcpy(path_copy, path.data(), path.size());
	}
	const int fd = descriptors::allocate(OPERATIONS);
	if (fd < 0) {
		free(path_copy);
		return fd;
	}
	detail::of(descriptors::open_file_of(fd)) = {path_copy, path.size()};
	return fd;
}

std::optional<std::string_view> path_of(const int fd)
{
	if (descriptors::operations_of(fd) != &OPERATIONS) {
		return std::nullopt;
	}
	return detail::path_of(detail::of(descriptors::open_file_of(fd)));
}

std::optional<std::string> path_from(const int dirfd, const char *path)
{
	if (path == nullptr) {
		errno = EFAULT;
		return std::nullopt;
	}
	if (path[0] == '/' || dirfd == AT_FDCWD) {
		return std::string{path};
	}
	const auto directory = path_of(dirfd);
	if (!directory) {
		errno = descriptors::operations_of(dirfd) == nullptr ? EBADF : ENOTDIR;
		return std::nullopt;
	}
	if (path[0] == '\0') {
		errno = ENOENT;	// AT_EMPTY_PATH is the caller's (fstatat)
		return std::nullopt;
	}
	std::string whole{"/"};
	whole += *directory;
	if (!directory->empty()) {
		whole += '/';
	}
	whole += path;
	return whole;
}

} // namespace qos::posix::directory_descriptors
