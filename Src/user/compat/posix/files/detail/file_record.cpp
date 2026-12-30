// What libposix keeps of an open file (see file_record.h)
#include "files/detail/file_record.h"

#include "files/files.h"
#include "shared_memory.h"
#include "files/paths.h"
#include "terminal.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <limits.h>
#include <unistd.h>

#include "qos/modules/channels.h"
#include "qos/modules/fs.h"
#include "qos/runtime/program.h"
#include "qos/runtime/stream.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace qos::posix::files::detail {

namespace descriptors = qos::posix::descriptors;

constinit PerFile<File> files;

void File::set_path(const std::string_view name)
{
	auto *const copy = static_cast<char *>(malloc(name.empty() ? 1 : name.size()));
	if (copy == nullptr) {
		return;
	}
	memcpy(copy, name.data(), name.size());
	free(path);
	path = copy;
	path_length = name.size();
}

bool move_open_away(const std::string_view name)
{
	static std::uint32_t moved = 0;
	const int files_count = descriptors::limit() + descriptors::STANDARD_COUNT;
	std::string hidden;
	for (int number = descriptors::STANDARD_COUNT; number < files_count; ++number) {
		const auto file = static_cast<descriptors::OpenFile>(number);
		if (!files.has(descriptors::index_of(file)) || descriptors::operations_of(file) != &FILE_OPERATIONS) {
			continue;
		}
		auto &record = files[descriptors::index_of(file)];
		if (record.path_view() != name) {
			continue;
		}
		if (hidden.empty()) {
			const auto slash = name.rfind('/');
			const auto directory = slash == std::string_view::npos ? std::string_view{} : name.substr(0, slash + 1);
			do {
				char suffix[16];
				snprintf(suffix, sizeof(suffix), ".u%x", ++moved);
				hidden = std::string{directory} + suffix;
			} while (fs::exists(hidden));
			if (!fs::rename(name, hidden)) {
				return false;	// unlink then tries to remove it
			}
		}
		record.set_path(hidden);
		record.is_unlinked = true;
	}
	return !hidden.empty();
}

std::string_view File::path_view() const
{
	return {path, path_length};
}

File &file_of(const descriptors::OpenFile file)
{
	return files[descriptors::index_of(file)];	// the table only dispatches open files of this kind here
}

qos::runtime::stream::Stream &stream_of(const descriptors::OpenFile file)
{
	switch (static_cast<int>(file)) {
	case 0:
		return qos::runtime::stream::in();
	case 1:
		return qos::runtime::stream::out();
	default:
		return qos::runtime::stream::err();
	}
}

std::string fs_path(const char *path)
{
	return qos::posix::paths::fs_path(path);
}

// QOS's files have no inode numbers, but programs tell files apart by them
// (tar: is this the archive itself?). So one from the absolute path
// (FNV-1a, never 0, below 2^31: the same as bin/linux's statx gives)
ino_t inode_of(const std::string_view path)
{
	std::uint64_t hash = 0xCBF29CE484222325;
	const auto mix = [&hash](const char c) { hash = (hash ^ static_cast<std::uint8_t>(c)) * 0x100000001B3; };
	mix('/');
	for (const char c : path) {
		mix(c);
	}
	return static_cast<ino_t>((hash & 0x7FFFFFFF) + 1);
}

int fill_status(const fs::Entry &entry, const std::string_view path, struct stat *status)
{
	*status = {};
	status->st_ino = inode_of(path);
	const bool is_directory = entry.type == fs::Type::DIRECTORY;
	const bool is_executable = is_directory || (entry.flags & fs::EXECUTABLE) != 0;
	const bool may_change = entry.clearance >= qos::runtime::clearance() && (entry.flags & fs::CORE) == 0;
	status->st_mode = (is_directory ? S_IFDIR : S_IFREG) | S_IRUSR | S_IRGRP | S_IROTH | (may_change ? S_IWUSR : 0)
		| (is_executable ? S_IXUSR | S_IXGRP | S_IXOTH : 0);
	if (entry.type == fs::Type::LINK) {
		status->st_mode = S_IFLNK | S_IRWXU | S_IRWXG | S_IRWXO;	// as Linux shows links; size: the target's length
	}
	if (entry.type == fs::Type::DEVICE) {
		status->st_mode = S_IFCHR | S_IRUSR | S_IWUSR | S_IRGRP | S_IWGRP | S_IROTH | S_IWOTH;	// as /dev/null on Linux
		status->st_blksize = FILE_BLOCK_SIZE;
	}
	if (entry.type == fs::Type::STREAM) {
		status->st_mode = S_IFIFO | S_IRUSR | S_IWUSR;
	}
	if (fs::Ownership ownership; fs::ownership(path, ownership)) {
		status->st_mode = (status->st_mode & S_IFMT) | ownership.mode;
		status->st_uid = ownership.user;
		status->st_gid = ownership.group;
	} else if (may_change && (entry.type == fs::Type::REGULAR || is_directory || entry.type == fs::Type::LINK)) {
		// a volume without owners: whoever asks, if they may change it, else
		// root (the user's choice, 2026-12-30)
		status->st_uid = getuid();
		status->st_gid = getgid();
	}
	status->st_size = entry.size == fs::NO_SIZE ? 0 : entry.size;
	status->st_nlink = 1;
	status->st_blksize = is_directory ? 0 : FILE_BLOCK_SIZE;
	if (entry.type == fs::Type::REGULAR || is_directory) {
		const auto modified = static_cast<time_t>(fs::modified(path));
		status->st_mtim.tv_sec = modified;
		status->st_atim.tv_sec = modified;
		status->st_ctim.tv_sec = modified;
	}
	return 0;
}


} // namespace qos::posix::files::detail
