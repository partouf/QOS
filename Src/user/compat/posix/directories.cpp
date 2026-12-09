// Directories (<dirent.h>) on the module fs (fs::entry: entry 0, 1, ... of
// a directory, by its path; "" is the root). picolibc defines DIR; here
// its buf holds the directory's path (count bytes, as fs takes it: no
// leading or trailing '/') and offset the next entry's index. A DIR is on
// the heap until closedir.
#include "paths.h"

#include <dirent.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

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
	auto name = qos::posix::paths::fs_path(path);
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

// fs::make_directory (no modes: QOS has none). Something by that name:
// EEXIST; no parent directory: ENOENT; refused otherwise (a layer without
// directories, a name the volume can't take, no room, the QOS format's
// directories only in the root): EACCES, as open's O_CREAT
int mkdir(const char *path, mode_t)
{
	if (path == nullptr) {
		errno = EFAULT;
		return -1;
	}
	const std::string_view name = qos::posix::paths::fs_path(path);
	if (fs::exists(name)) {
		errno = EEXIST;
		return -1;
	}
	if (!fs::make_directory(name)) {
		const auto slash = name.rfind('/');
		fs::Entry parent;
		const bool has_parent = slash == std::string_view::npos
			|| (fs::status(name.substr(0, slash), parent) && parent.type == fs::Type::DIRECTORY);
		errno = has_parent ? EACCES : ENOENT;
		return -1;
	}
	return 0;
}

// fs can't remove directories yet: one that exists is ENOTSUP
int rmdir(const char *path)
{
	if (path == nullptr) {
		errno = EFAULT;
		return -1;
	}
	const auto type = fs::type(qos::posix::paths::fs_path(path));
	errno = type == fs::Type::DIRECTORY ? ENOTSUP : type == fs::Type::NOT_FOUND ? ENOENT : ENOTDIR;
	return -1;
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
