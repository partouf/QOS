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

int fill_status(const fs::Entry &entry, const std::string_view path, struct stat *status)
{
	*status = {};
	const bool is_directory = entry.type == fs::Type::DIRECTORY;
	const bool is_executable = is_directory || (entry.flags & fs::EXECUTABLE) != 0;
	status->st_mode = (is_directory ? S_IFDIR : S_IFREG) | S_IRUSR | S_IRGRP | S_IROTH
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
