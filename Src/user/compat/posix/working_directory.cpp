// The working directory: the environment group's (module userenv,
// paths.h), shared with the program's starter and the programs it starts,
// so a chdir here is also theirs. getcwd gives it, chdir sets it to a
// directory that exists (a missing path ENOENT, a file ENOTDIR). realpath
// makes a path absolute and plain ("." and ".." worked out, no "//"),
// checking that it exists.
#include "descriptors.h"
#include "paths.h"

#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "qos/modules/fs.h"
#include "qos/modules/userenv.h"
#include "qos/runtime/program.h"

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

int chdir(const char *path)
{
	if (path == nullptr) {
		return qos::posix::descriptors::failed(EFAULT);
	}
	if (path[0] == '\0') {
		return qos::posix::descriptors::failed(ENOENT);
	}
	const auto plain = qos::posix::paths::fs_path(path);
	if (!plain.empty()) {	// the root is always there
		const auto type = fs::type(plain);
		if (type == fs::Type::NOT_FOUND) {
			return qos::posix::descriptors::failed(ENOENT);
		}
		if (type != fs::Type::DIRECTORY) {
			return qos::posix::descriptors::failed(ENOTDIR);
		}
	}
	if (plain.size() + 1 > userenv::MAX_CWD) {
		return qos::posix::descriptors::failed(ENAMETOOLONG);
	}
	if (!userenv::set_cwd(qos::runtime::userenv_group(), "/" + plain)) {
		return qos::posix::descriptors::failed(ENOTSUP);	// no group (joining failed at the start)
	}
	return 0;
}

// No directory descriptors: any open descriptor is ENOTDIR
int fchdir(const int fd)
{
	return qos::posix::descriptors::failed(qos::posix::descriptors::operations_of(fd) == nullptr ? EBADF : ENOTDIR);
}

char *realpath(const char *__restrict path, char *__restrict resolved)
{
	if (path == nullptr) {
		errno = EINVAL;
		return nullptr;
	}
	const auto plain = qos::posix::paths::fs_path(path);
	if (path[0] == '\0' || (!plain.empty() && fs::type(plain) == fs::Type::NOT_FOUND)) {
		errno = ENOENT;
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
