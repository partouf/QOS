// Open directories of Linux programs (directories.h)
#include "directories.h"
#include "translation.h"

#include "qos/modules/fs.h"

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <memory>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace linux_layer::directories::detail {

// Linux's d_type
constexpr std::uint8_t CHARACTER_DEVICE = 2;
constexpr std::uint8_t DIRECTORY = 4;
constexpr std::uint8_t REGULAR = 8;
constexpr std::uint8_t PIPE = 1;
constexpr std::uint8_t LINK = 10;

struct Entry {
	std::string name;
	std::uint8_t type;
};

struct Directory {
	std::string path;	// absolute
	bool is_listed;		// entries made
	std::vector<Entry> entries;
	std::size_t next;	// the first one not given yet
};

struct Open {
	int descriptor;
	std::shared_ptr<Directory> directory;	// shared by its copies
};
std::vector<Open> open_ones;

// Linux's struct linux_dirent64, without the name behind it
struct [[gnu::packed]] Record {
	std::uint64_t inode;
	std::int64_t next_position;
	std::uint16_t length;	// of the whole record, a multiple of 8
	std::uint8_t type;
};
static_assert(sizeof(Record) == 19);

Directory *find(const int descriptor)
{
	const auto found = std::ranges::find(open_ones, descriptor, &Open::descriptor);
	return found != open_ones.end() ? found->directory.get() : nullptr;
}

std::uint8_t type_of(const fs::Type type)
{
	switch (type) {
	case fs::Type::DIRECTORY: return DIRECTORY;
	case fs::Type::LINK: return LINK;
	case fs::Type::DEVICE: return CHARACTER_DEVICE;
	case fs::Type::STREAM: return PIPE;
	default: return REGULAR;
	}
}

void make_list(Directory &directory)
{
	directory.entries = {{".", DIRECTORY}, {"..", DIRECTORY}};
	const auto path = std::string_view{directory.path}.substr(1);	// as fs takes it
	fs::Entry entry;
	std::string name;
	for (std::uint32_t index = 0; fs::entry(path, index, entry, name); ++index) {
		directory.entries.push_back({name, type_of(entry.type)});
	}
	directory.is_listed = true;
}

} // namespace linux_layer::directories::detail

namespace linux_layer::directories {

std::int32_t open(const char *path, const int flags, const bool is_only_path)
{
	struct stat status;
	if (stat(path, &status) != 0) {
		return -translation::linux_error(errno);
	}
	if (!S_ISDIR(status.st_mode)) {
		return -ENOTDIR;
	}
	if ((flags & O_ACCMODE) != O_RDONLY) {
		return -EISDIR;
	}
	if (!is_only_path && access(path, R_OK) != 0) {
		return -translation::linux_error(errno);
	}
	const std::unique_ptr<char, decltype(&std::free)> absolute{realpath(path, nullptr), &std::free};
	if (absolute == nullptr) {
		return -translation::linux_error(errno);
	}
	const int descriptor = ::open("/dev/null", O_RDONLY | (flags & O_CLOEXEC));
	if (descriptor == -1) {
		return -translation::linux_error(errno);
	}
	detail::open_ones.push_back({descriptor, std::shared_ptr<detail::Directory>{new detail::Directory{absolute.get(), false, {}, 0}}});
	return descriptor;
}

bool is_open(const int descriptor) { return detail::find(descriptor) != nullptr; }

const std::string &path_of(const int descriptor) { return detail::find(descriptor)->path; }

std::string resolve(const int descriptor, const char *path)
{
	const auto *directory = path[0] == '/' || path[0] == '\0' ? nullptr : detail::find(descriptor);
	return directory == nullptr ? std::string{path} : directory->path + (directory->path == "/" ? "" : "/") + path;
}

std::int32_t list(const int descriptor, char *into, const std::uint32_t size)
{
	auto *directory = detail::find(descriptor);
	if (directory == nullptr) {
		return -(fcntl(descriptor, F_GETFD) == -1 ? EBADF : ENOTDIR);
	}
	if (!directory->is_listed) {
		detail::make_list(*directory);
	}
	std::uint32_t done = 0;
	for (; directory->next < directory->entries.size(); ++directory->next) {
		const auto &entry = directory->entries[directory->next];
		const auto length = static_cast<std::uint32_t>((sizeof(detail::Record) + entry.name.size() + 1 + 7) & ~std::size_t{7});
		if (length > size - done) {
			if (done == 0) {
				return -EINVAL;	// not even one
			}
			break;
		}
		const auto position = static_cast<std::int64_t>(directory->next + 1);
		const detail::Record record{static_cast<std::uint64_t>(position), position, static_cast<std::uint16_t>(length), entry.type};
		std::memset(into + done, 0, length);
		std::memcpy(into + done, &record, sizeof(record));
		entry.name.copy(into + done + sizeof(record), entry.name.size());
		done += length;
	}
	return static_cast<std::int32_t>(done);
}

std::int32_t seek(const int descriptor, const std::int64_t position)
{
	auto &directory = *detail::find(descriptor);
	if (position < 0) {
		return -EINVAL;
	}
	directory.is_listed = directory.is_listed && position != 0;
	directory.next = static_cast<std::size_t>(position);
	return static_cast<std::int32_t>(position);
}

void copy(const int descriptor, const int copy)
{
	const auto found = std::ranges::find(detail::open_ones, descriptor, &detail::Open::descriptor);
	if (found != detail::open_ones.end()) {
		detail::open_ones.push_back({copy, std::shared_ptr{found->directory}});
	}
}

void forget(const int descriptor)
{
	std::erase_if(detail::open_ones, [descriptor](const detail::Open &one) { return one.descriptor == descriptor; });
}

} // namespace linux_layer::directories
