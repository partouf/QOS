// Directories (<dirent.h>) on the module fs (fs::entry: entry 0, 1, ... of
// a directory, by its path; "" is the root). picolibc defines DIR; here
// its buf holds the directory's path (count bytes, as fs takes it: no
// leading or trailing '/') and offset the next entry's index. A DIR is on
// the heap until closedir.
#include <dirent.h>
#include <errno.h>
#include <stdlib.h>
#include <sys/stat.h>

#include "qos/modules/fs.h"

#include <cstddef>
#include <cstring>
#include <string_view>

namespace qos::posix::directories::detail {

constexpr std::size_t MAX_PATH = sizeof(DIR::buf);

std::string_view path_of(const DIR &directory)
{
	return std::string_view{directory.buf, directory.count};
}

} // namespace qos::posix::directories::detail

DIR *opendir(const char *path)
{
	namespace detail = qos::posix::directories::detail;
	if (path == nullptr) {
		errno = EFAULT;
		return nullptr;
	}
	std::string_view name{path};
	while (!name.empty() && name.front() == '/') {
		name.remove_prefix(1);
	}
	while (!name.empty() && name.back() == '/') {
		name.remove_suffix(1);
	}
	if (name == ".") {
		name = {};	// the root: there is no working directory
	}
	if (name.size() > detail::MAX_PATH) {
		errno = ENAMETOOLONG;
		return nullptr;
	}
	if (!name.empty()) {
		const auto type = fs::type(name);
		if (type != fs::Type::DIRECTORY) {
			errno = type == fs::Type::NOT_FOUND ? ENOENT : ENOTDIR;
			return nullptr;
		}
	}
	auto *directory = static_cast<DIR *>(calloc(1, sizeof(DIR)));
	if (directory == nullptr) {
		errno = ENOMEM;
		return nullptr;
	}
	directory->fd = -1;
	std::memcpy(directory->buf, name.data(), name.size());
	directory->count = name.size();
	return directory;
}

struct dirent *readdir(DIR *directory)
{
	namespace detail = qos::posix::directories::detail;
	if (directory == nullptr) {
		errno = EBADF;
		return nullptr;
	}
	fs::Entry entry;
	if (!fs::entry(detail::path_of(*directory), static_cast<std::uint32_t>(directory->offset), entry)) {
		return nullptr;	// the end (errno unchanged)
	}
	auto &result = directory->dirent;
	const std::size_t length = entry.name_length < sizeof(entry.name) ? entry.name_length : sizeof(entry.name);
	const std::size_t fits = length < sizeof(result.d_name) - 1 ? length : sizeof(result.d_name) - 1;
	std::memcpy(result.d_name, entry.name, fits);
	result.d_name[fits] = '\0';
	result.d_type = entry.type == fs::Type::DIRECTORY ? DT_DIR : DT_REG;
	result.d_ino = directory->offset + 1;
	++directory->offset;
	return &result;
}

void rewinddir(DIR *directory)
{
	if (directory != nullptr) {
		directory->offset = 0;
	}
}

int closedir(DIR *directory)
{
	if (directory == nullptr) {
		errno = EBADF;
		return -1;
	}
	free(directory);
	return 0;
}

// fs can't make directories (qosfs does, on the host): an existing one is
// EEXIST, anything else ENOTSUP
int mkdir(const char *path, mode_t)
{
	if (path == nullptr) {
		errno = EFAULT;
		return -1;
	}
	std::string_view name{path};
	while (!name.empty() && name.front() == '/') {
		name.remove_prefix(1);
	}
	errno = fs::exists(name) ? EEXIST : ENOTSUP;
	return -1;
}
