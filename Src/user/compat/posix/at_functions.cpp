// The *at functions (openat, fstatat, mkdirat, ...): a path from a
// directory descriptor. QOS has no directory descriptors yet, so a path
// may come with AT_FDCWD (a relative one is then taken from the working
// directory, paths.h), or be absolute, and is then the plain call's (open, stat, mkdir, ...); any other dirfd is ENOTDIR (EBADF if
// it isn't open). Also access, which they share: QOS has no permissions
// besides "executable", so what exists may be read and written.
#include "descriptors.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

namespace qos::posix::at_functions::detail {

namespace descriptors = qos::posix::descriptors;

// Whether path may be taken as it is, with dirfd; errno set if not
bool is_usable(const int dirfd, const char *path)
{
	if (path == nullptr) {
		errno = EFAULT;
		return false;
	}
	if (path[0] == '/' || dirfd == AT_FDCWD) {
		return true;
	}
	errno = descriptors::operations_of(dirfd) == nullptr ? EBADF : ENOTDIR;
	return false;
}

} // namespace qos::posix::at_functions::detail

int access(const char *path, const int mode)
{
	struct stat status;
	if (stat(path, &status) != 0) {
		return -1;
	}
	// X_OK asks for a program (fs::EXECUTABLE, chmod's x bits) or a directory
	if ((mode & X_OK) != 0 && (status.st_mode & S_IXUSR) == 0 && !S_ISDIR(status.st_mode)) {
		errno = EACCES;
		return -1;
	}
	return 0;
}

int openat(const int dirfd, const char *path, const int flags, ...)
{
	va_list arguments;
	va_start(arguments, flags);
	const mode_t mode = (flags & O_CREAT) != 0 ? static_cast<mode_t>(va_arg(arguments, int)) : 0;
	va_end(arguments);
	if (!qos::posix::at_functions::detail::is_usable(dirfd, path)) {
		return -1;
	}
	return open(path, flags, mode);
}

int fstatat(const int dirfd, const char *path, struct stat *status, const int flags)
{
	if (path != nullptr && path[0] == '\0' && (flags & AT_EMPTY_PATH) != 0) {
		return fstat(dirfd, status);
	}
	if (!qos::posix::at_functions::detail::is_usable(dirfd, path)) {
		return -1;
	}
	return (flags & AT_SYMLINK_NOFOLLOW) != 0 ? lstat(path, status) : stat(path, status);
}

int faccessat(const int dirfd, const char *path, const int mode, int)
{
	if (!qos::posix::at_functions::detail::is_usable(dirfd, path)) {
		return -1;
	}
	return access(path, mode);
}

int mkdirat(const int dirfd, const char *path, const mode_t mode)
{
	if (!qos::posix::at_functions::detail::is_usable(dirfd, path)) {
		return -1;
	}
	return mkdir(path, mode);
}

// A directory can't be removed yet (fs::remove refuses them): AT_REMOVEDIR
// is ENOTSUP
int unlinkat(const int dirfd, const char *path, const int flags)
{
	if (!qos::posix::at_functions::detail::is_usable(dirfd, path)) {
		return -1;
	}
	if ((flags & AT_REMOVEDIR) != 0) {
		return qos::posix::descriptors::failed(ENOTSUP);
	}
	return unlink(path);
}

// No picolibc header declares it (POSIX has it in <stdio.h>): C linkage here
extern "C" int renameat(const int from_dirfd, const char *from, const int to_dirfd, const char *to)
{
	namespace detail = qos::posix::at_functions::detail;
	if (!detail::is_usable(from_dirfd, from) || !detail::is_usable(to_dirfd, to)) {
		return -1;
	}
	return rename(from, to);
}

ssize_t readlinkat(const int dirfd, const char *__restrict path, char *__restrict into, const size_t size)
{
	if (!qos::posix::at_functions::detail::is_usable(dirfd, path)) {
		return -1;
	}
	return readlink(path, into, size);
}

int fchmodat(const int dirfd, const char *path, const mode_t mode, int)
{
	if (!qos::posix::at_functions::detail::is_usable(dirfd, path)) {
		return -1;
	}
	return chmod(path, mode);
}

// The disk's file systems have no links (fs's layers have a few of their
// own, proc/self/exe): EPERM, as for a file system without them
int linkat(int, const char *, int, const char *, int)
{
	return qos::posix::descriptors::failed(EPERM);
}

int symlinkat(const char *, int, const char *)
{
	return qos::posix::descriptors::failed(EPERM);
}

// QOS's files carry no times: nothing to set on one that exists
int utimensat(const int dirfd, const char *path, const struct timespec[2], const int flags)
{
	struct stat status;
	return fstatat(dirfd, path, &status, flags & AT_SYMLINK_NOFOLLOW);
}

int futimens(const int fd, const struct timespec[2])
{
	struct stat status;
	return fstat(fd, &status);
}

// As utimensat: QOS keeps no times, so only whether path is there
int utimes(const char *path, const struct timeval[2])
{
	struct stat status;
	return stat(path, &status);
}
