// The working directory: QOS has none (paths.h: a relative path is taken
// from the root), so it is always the root: getcwd gives "/", chdir
// accepts only the root (anything else ENOTSUP, a missing path ENOENT,
// a file ENOTDIR). realpath makes a path absolute and plain ("." and ".."
// worked out, no "//"), checking that it exists.
#include "descriptors.h"
#include "paths.h"

#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "qos/modules/fs.h"

#include <string>
#include <string_view>

namespace qos::posix::working_directory::detail {

// path as fs takes it, "." and ".." worked out ("a/./b/../c" is "a/c");
// false if ".." would leave the root
bool plain(const std::string_view path, std::string &result)
{
	result.clear();
	std::size_t at = 0;
	while (at <= path.size()) {
		const auto slash = path.find('/', at);
		const auto end = slash == std::string_view::npos ? path.size() : slash;
		const auto part = path.substr(at, end - at);
		if (part == "..") {
			if (result.empty()) {
				return false;
			}
			const auto last = result.rfind('/');
			result.erase(last == std::string::npos ? 0 : last);
		} else if (!part.empty() && part != ".") {
			if (!result.empty()) {
				result += '/';
			}
			result += part;
		}
		at = end + 1;
	}
	return true;
}

} // namespace qos::posix::working_directory::detail

char *getcwd(char *buffer, const size_t size)
{
	if (buffer == nullptr) {	// as glibc: one of size bytes (at least what it needs) is made
		buffer = static_cast<char *>(malloc(size < 2 ? 2 : size));
		if (buffer == nullptr) {
			errno = ENOMEM;
			return nullptr;
		}
	} else if (size < 2) {
		errno = size == 0 ? EINVAL : ERANGE;
		return nullptr;
	}
	buffer[0] = '/';
	buffer[1] = '\0';
	return buffer;
}

int chdir(const char *path)
{
	if (path == nullptr) {
		return qos::posix::descriptors::failed(EFAULT);
	}
	std::string plain;
	if (!qos::posix::working_directory::detail::plain(qos::posix::paths::fs_path(path), plain)) {
		return qos::posix::descriptors::failed(ENOENT);
	}
	const auto type = fs::type(plain);
	if (type == fs::Type::NOT_FOUND) {
		return qos::posix::descriptors::failed(ENOENT);
	}
	if (type != fs::Type::DIRECTORY) {
		return qos::posix::descriptors::failed(ENOTDIR);
	}
	return plain.empty() ? 0 : qos::posix::descriptors::failed(ENOTSUP);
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
	std::string plain;
	if (!qos::posix::working_directory::detail::plain(qos::posix::paths::fs_path(path), plain)
		|| fs::type(plain) == fs::Type::NOT_FOUND) {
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
