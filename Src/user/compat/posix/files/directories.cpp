// Directories (<dirent.h>) on the module fs (fs::entry: entry 0, 1, ... of
// a directory, by its path; "" is the root). picolibc defines DIR; here
// its buf holds the directory's path (count bytes, as fs takes it: no
// leading or trailing '/'), offset the next entry's index and fd a
// directory descriptor (directory_descriptors.h) or -1. A DIR is on
// the heap until closedir.
#include "descriptors.h"
#include "files/directory_descriptors.h"
#include "files/paths.h"
#include "files/detail/file_record.h"

#include <dirent.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "qos/modules/fs.h"
#include "qos/runtime/paths.h"

#include <cstddef>
#include <cstring>
#include <span>
#include <string>
#include <string_view>

namespace qos::posix::directories::detail {

std::string_view path_of(const DIR &directory)
{
	return std::string_view{directory.buf, directory.count};
}

// scandir's comparison while qsort sorts (one thread)
int (*scandir_compare)(const struct dirent **, const struct dirent **);

} // namespace qos::posix::directories::detail

DIR *opendir(const char *path)
{
	namespace detail = qos::posix::directories::detail;
	if (path == nullptr) {
		errno = EFAULT;
		return nullptr;
	}
	const auto name = qos::posix::paths::fs_path(path);
	if (!name.empty()) {
		fs::Entry entry;
		const bool exists = fs::status(name, entry);
		if (!exists || entry.type != fs::Type::DIRECTORY) {
			errno = exists ? ENOTDIR : qos::posix::paths::why_missing(name);
			return nullptr;
		}
	}
	if (qos::runtime::paths::access(name, fs::MAY_READ) != fs::AccessResult::ALLOWED) {
		errno = EACCES;
		return nullptr;
	}
	// its path in buf, DIR's last member: room behind it for a longer one
	const auto beyond = name.size() > sizeof(DIR::buf) ? name.size() - sizeof(DIR::buf) : 0;
	auto *directory = static_cast<DIR *>(calloc(1, sizeof(DIR) + beyond));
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
	auto &result = directory->dirent;
	// the name into d_name, as far as the C library's struct dirent has room (NAME_MAX)
	if (!fs::entry(detail::path_of(*directory), static_cast<std::uint32_t>(directory->offset),
		    std::span<char>{reinterpret_cast<char *>(&entry), sizeof(entry)},
		    std::span<char>{result.d_name, sizeof(result.d_name) - 1})) {
		return nullptr;	// the end (errno unchanged)
	}
	const std::size_t fits = entry.name_length < sizeof(result.d_name) - 1 ? entry.name_length : sizeof(result.d_name) - 1;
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

// A DIR's fd: the directory descriptor it was made from (fdopendir), or
// one made the first time dirfd asks; closedir closes it
DIR *fdopendir(const int fd)
{
	namespace descriptors = qos::posix::descriptors;
	const auto path = qos::posix::directory_descriptors::path_of(fd);
	if (!path) {
		errno = descriptors::operations_of(fd) == nullptr ? EBADF : ENOTDIR;
		return nullptr;
	}
	DIR *directory = opendir(("/" + std::string{*path}).c_str());
	if (directory != nullptr) {
		directory->fd = fd;
	}
	return directory;
}

int dirfd(DIR *directory)
{
	namespace detail = qos::posix::directories::detail;
	if (directory == nullptr) {
		errno = EINVAL;
		return -1;
	}
	if (directory->fd < 0) {
		directory->fd = qos::posix::directory_descriptors::open(detail::path_of(*directory));
	}
	return directory->fd;
}

int closedir(DIR *directory)
{
	if (directory == nullptr) {
		errno = EBADF;
		return -1;
	}
	if (directory->fd >= 0) {
		close(directory->fd);
	}
	free(directory);
	return 0;
}

// fs::make_directory (no modes: QOS has none). Something by that name:
// EEXIST; in a directory of the QOS format (directories only in its root):
// ENOTSUP; otherwise why it couldn't be made (paths::why_not_made: no
// parent directory ENOENT, not the program's to change EACCES, else ENOSPC)
int mkdir(const char *path, const mode_t mode)
{
	if (path == nullptr) {
		errno = EFAULT;
		return -1;
	}
	const std::string name = qos::posix::paths::fs_path(path);
	if (fs::exists(name)) {
		errno = EEXIST;
		return -1;
	}
	if (!fs::make_directory(name)) {
		// the QOS format has directories only in its root
		const auto slash = name.rfind('/');
		fs::Space space;
		const bool is_nested_on_qos = slash != std::string::npos && fs::space(name.substr(0, slash), space)
			&& space.kind == fs::VolumeKind::QOS;
		errno = is_nested_on_qos ? ENOTSUP : qos::posix::paths::why_not_made(name);
		return -1;
	}
	qos::posix::files::detail::give_mode(name, mode);
	return 0;
}

// An empty directory away (fs::remove: on a FAT volume, the data
// partition; QOS's own volume keeps its directories: EACCES)
int rmdir(const char *path)
{
	if (path == nullptr) {
		errno = EFAULT;
		return -1;
	}
	const auto where = qos::posix::paths::fs_path(path);
	fs::Entry entry;
	if (!fs::status(where, entry)) {
		errno = qos::posix::paths::why_missing(where);
		return -1;
	}
	if (entry.type != fs::Type::DIRECTORY) {
		errno = ENOTDIR;
		return -1;
	}
	fs::Entry first;
	std::string name;
	if (fs::entry(where, 0, first, name)) {
		errno = ENOTEMPTY;
		return -1;
	}
	if (!fs::remove(where)) {
		errno = EACCES;
		return -1;
	}
	return 0;
}

// A new directory whose name is template's with its last six X replaced
// (from the clock), tried until one is free
char *mkdtemp(char *name_template)
{
	const auto length = name_template != nullptr ? strlen(name_template) : 0;
	if (length < 6 || strcmp(name_template + length - 6, "XXXXXX") != 0) {
		errno = EINVAL;
		return nullptr;
	}
	static const char LETTERS[] = "abcdefghijklmnopqrstuvwxyz0123456789";
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	unsigned long seed = static_cast<unsigned long>(now.tv_nsec) ^ static_cast<unsigned long>(now.tv_sec);
	for (int attempt = 0; attempt < 100; ++attempt) {
		auto value = seed + static_cast<unsigned long>(attempt) * 7919;
		for (std::size_t i = length - 6; i < length; ++i) {
			name_template[i] = LETTERS[value % (sizeof(LETTERS) - 1)];
			value /= sizeof(LETTERS) - 1;
		}
		if (mkdir(name_template, 0700) == 0) {
			return name_template;
		}
		if (errno != EEXIST) {
			return nullptr;
		}
	}
	errno = EEXIST;
	return nullptr;
}

// The entries of path that filter takes (all without one), in an array
// of malloc'ed copies, sorted with compare if given
int scandir(const char *path, struct dirent ***list, int (*filter)(const struct dirent *),
	int (*compare)(const struct dirent **, const struct dirent **))
{
	DIR *directory = opendir(path);
	if (directory == nullptr) {
		return -1;
	}
	struct dirent **entries = nullptr;
	int count = 0;
	int room = 0;
	while (const struct dirent *entry = readdir(directory)) {
		if (filter != nullptr && filter(entry) == 0) {
			continue;
		}
		if (count == room) {
			room = room == 0 ? 16 : room * 2;
			auto *grown = static_cast<struct dirent **>(realloc(entries, room * sizeof(*entries)));
			if (grown == nullptr) {
				break;
			}
			entries = grown;
		}
		auto *copy = static_cast<struct dirent *>(malloc(sizeof(*entry)));
		if (copy == nullptr) {
			break;
		}
		memcpy(copy, entry, sizeof(*entry));
		entries[count++] = copy;
	}
	closedir(directory);
	if (compare != nullptr && count > 1) {
		qos::posix::directories::detail::scandir_compare = compare;
		qsort(entries, count, sizeof(*entries), [](const void *a, const void *b) {
			// qsort hands out pointers to the array's elements (struct dirent *)
			return qos::posix::directories::detail::scandir_compare(
				const_cast<const struct dirent **>(static_cast<const struct dirent *const *>(a)),
				const_cast<const struct dirent **>(static_cast<const struct dirent *const *>(b)));
		});
	}
	*list = entries;
	return count;
}

// scandir's comparison by name, in the locale's collating order
int alphasort(const struct dirent **a, const struct dirent **b)
{
	return strcoll((*a)->d_name, (*b)->d_name);
}
