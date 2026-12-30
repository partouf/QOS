// The working directory: the environment group's (module userenv,
// paths.h), shared with the program's starter and the programs it starts,
// so a chdir here is also theirs. getcwd gives it, chdir sets it to a
// directory that exists (a missing path ENOENT, a file ENOTDIR). realpath
// makes a path absolute and plain ("." and ".." worked out, no "//"),
// checking that it exists.
#include "descriptors.h"
#include "files/directory_descriptors.h"
#include "files/paths.h"

#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "qos/modules/fs.h"
#include "qos/runtime/paths.h"

#include <string>

char *getcwd(char *buffer, const size_t size)
{
	const auto cwd = qos::posix::paths::working_directory();
	if (buffer == nullptr) {	// as glibc: one of size bytes (at least what it needs) is made
		const auto needed = cwd.size() + 1;
		buffer = static_cast<char *>(malloc(size < needed ? needed : size));
		if (buffer == nullptr) {
			errno = ENOMEM;
			return nullptr;
		}
	} else if (size == 0) {
		errno = EINVAL;
		return nullptr;
	} else if (size < cwd.size() + 1) {
		errno = ERANGE;
		return nullptr;
	}
	memcpy(buffer, cwd.data(), cwd.size());
	buffer[cwd.size()] = '\0';
	return buffer;
}

// The runtime's (qos::runtime::paths::change_working_directory), its
// result as errno
int chdir(const char *path)
{
	namespace paths = qos::runtime::paths;
	if (path == nullptr) {
		return qos::posix::descriptors::failed(EFAULT);
	}
	const auto changed = paths::change_working_directory(path);
	if (changed) {
		return 0;
	}
	switch (changed.error()) {
	case paths::DirectoryError::NOT_FOUND: return qos::posix::descriptors::failed(ENOENT);
	case paths::DirectoryError::NOT_A_DIRECTORY: return qos::posix::descriptors::failed(ENOTDIR);
	case paths::DirectoryError::NOT_ALLOWED: return qos::posix::descriptors::failed(EACCES);
	case paths::DirectoryError::TOO_LONG: return qos::posix::descriptors::failed(ENAMETOOLONG);
	case paths::DirectoryError::NO_GROUP: break;	// joining failed at the start
	}
	return qos::posix::descriptors::failed(ENOTSUP);
}

// chdir to a directory descriptor's directory (directory_descriptors.h);
// any other open descriptor is ENOTDIR
int fchdir(const int fd)
{
	namespace descriptors = qos::posix::descriptors;
	const auto path = qos::posix::directory_descriptors::path_of(fd);
	if (!path) {
		return descriptors::failed(descriptors::operations_of(fd) == nullptr ? EBADF : ENOTDIR);
	}
	return chdir(("/" + std::string{*path}).c_str());
}

char *realpath(const char *__restrict path, char *__restrict resolved)
{
	if (path == nullptr) {
		errno = EINVAL;
		return nullptr;
	}
	const auto plain = qos::posix::paths::fs_path(path);
	if (path[0] == '\0' || (!plain.empty() && !fs::exists(plain))) {
		errno = path[0] == '\0' ? ENOENT : qos::posix::paths::why_missing(plain);
		return nullptr;
	}
	if (plain.size() + 2 > PATH_MAX) {
		errno = ENAMETOOLONG;
		return nullptr;
	}
	if (resolved == nullptr) {
		resolved = static_cast<char *>(malloc(PATH_MAX));
		if (resolved == nullptr) {
			errno = ENOMEM;
			return nullptr;
		}
	}
	resolved[0] = '/';
	memcpy(resolved + 1, plain.data(), plain.size());
	resolved[plain.size() + 1] = '\0';
	return resolved;
}
