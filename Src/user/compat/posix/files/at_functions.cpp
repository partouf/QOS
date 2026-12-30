// The *at functions (openat, fstatat, mkdirat, ...): a path from a
// directory descriptor (directory_descriptors.h), AT_FDCWD (a relative one
// is then taken from the working directory, paths.h), or an absolute one;
// each becomes the plain call's (open, stat, mkdir, ...) with that path. Any
// other dirfd is ENOTDIR (EBADF if it isn't open). Also access, which they
// share: QOS has no permissions besides "executable", so what exists may be
// read and written.
#include "descriptors.h"
#include "files/directory_descriptors.h"
#include "files/paths.h"
#include "qos/runtime/program.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

int access(const char *path, const int mode)
{
	struct stat status;
	if (stat(path, &status) != 0) {
		return -1;
	}
	// X_OK asks for a program (fs::EXECUTABLE, chmod's x bits) or a directory
	if ((mode & X_OK) != 0 && (status.st_mode & (S_IXUSR | S_IXGRP | S_IXOTH)) == 0 && !S_ISDIR(status.st_mode)) {
		errno = EACCES;
		return -1;
	}
	// W_OK by clearance, which is what fs goes by, on ext4 too
	const auto followed = qos::posix::paths::follow(path);
	if ((mode & W_OK) != 0 && followed && followed->entry && (S_ISREG(status.st_mode) || S_ISDIR(status.st_mode))
		&& followed->entry->clearance < qos::runtime::clearance()) {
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
	const auto whole = qos::posix::directory_descriptors::path_from(dirfd, path);
	return whole ? open(whole->c_str(), flags, mode) : -1;
}

int fstatat(const int dirfd, const char *path, struct stat *status, const int flags)
{
	if (path != nullptr && path[0] == '\0' && (flags & AT_EMPTY_PATH) != 0) {
		return fstat(dirfd, status);
	}
	const auto whole = qos::posix::directory_descriptors::path_from(dirfd, path);
	if (!whole) {
		return -1;
	}
	return (flags & AT_SYMLINK_NOFOLLOW) != 0 ? lstat(whole->c_str(), status) : stat(whole->c_str(), status);
}

int faccessat(const int dirfd, const char *path, const int mode, int)
{
	const auto whole = qos::posix::directory_descriptors::path_from(dirfd, path);
	return whole ? access(whole->c_str(), mode) : -1;
}

int mkdirat(const int dirfd, const char *path, const mode_t mode)
{
	const auto whole = qos::posix::directory_descriptors::path_from(dirfd, path);
	return whole ? mkdir(whole->c_str(), mode) : -1;
}

// AT_REMOVEDIR: rmdir's
int unlinkat(const int dirfd, const char *path, const int flags)
{
	const auto whole = qos::posix::directory_descriptors::path_from(dirfd, path);
	if (!whole) {
		return -1;
	}
	return (flags & AT_REMOVEDIR) != 0 ? rmdir(whole->c_str()) : unlink(whole->c_str());
}

// No picolibc header declares it (POSIX has it in <stdio.h>): C linkage here
extern "C" int renameat(const int from_dirfd, const char *from, const int to_dirfd, const char *to)
{
	namespace directory_descriptors = qos::posix::directory_descriptors;
	const auto whole_from = directory_descriptors::path_from(from_dirfd, from);
	const auto whole_to = whole_from ? directory_descriptors::path_from(to_dirfd, to) : std::nullopt;
	return whole_to ? rename(whole_from->c_str(), whole_to->c_str()) : -1;
}

ssize_t readlinkat(const int dirfd, const char *__restrict path, char *__restrict into, const size_t size)
{
	const auto whole = qos::posix::directory_descriptors::path_from(dirfd, path);
	return whole ? readlink(whole->c_str(), into, size) : -1;
}

int fchmodat(const int dirfd, const char *path, const mode_t mode, int)
{
	const auto whole = qos::posix::directory_descriptors::path_from(dirfd, path);
	return whole ? chmod(whole->c_str(), mode) : -1;
}

int fchownat(const int dirfd, const char *path, const uid_t user, const gid_t group, const int flags)
{
	if (path != nullptr && path[0] == '\0' && (flags & AT_EMPTY_PATH) != 0) {
		return fchown(dirfd, user, group);
	}
	const auto whole = qos::posix::directory_descriptors::path_from(dirfd, path);
	if (!whole) {
		return -1;
	}
	return (flags & AT_SYMLINK_NOFOLLOW) != 0 ? lchown(whole->c_str(), user, group) : chown(whole->c_str(), user, group);
}

// No links on QOS's file systems: link's and symlink's answer (files.cpp),
// for the paths from the directories (the flags change nothing then)
int linkat(const int existing_dirfd, const char *existing, const int made_dirfd, const char *made, int)
{
	const auto from = qos::posix::directory_descriptors::path_from(existing_dirfd, existing);
	const auto to = qos::posix::directory_descriptors::path_from(made_dirfd, made);
	return from && to ? link(from->c_str(), to->c_str()) : -1;
}

int symlinkat(const char *target, const int made_dirfd, const char *made)
{
	const auto to = qos::posix::directory_descriptors::path_from(made_dirfd, made);
	return to ? symlink(target, to->c_str()) : -1;
}

// fs has no call that sets a file's times: only whether the file is there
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

int utimes(const char *path, const struct timeval[2])
{
	struct stat status;
	return stat(path, &status);
}
