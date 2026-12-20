// What libposix keeps of an open file, by open file, and what both of its
// descriptor kinds use (file_record.cpp)
#pragma once

#include "descriptors.h"
#include "per_file.h"

#include "qos/modules/fs.h"
#include "qos/runtime/stream.h"

#include <sys/stat.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace qos::posix::files::detail {

namespace descriptors = qos::posix::descriptors;

// st_blksize of a file, the size of stdio's buffer for it (picolibc's
// fstat-bufsiz): every fs::write flushes the disk, so few big ones
constexpr blksize_t FILE_BLOCK_SIZE = 16384;

struct File {
	bool can_read;
	bool can_write;
	bool append;	// every write at the end
	bool is_device;	// fs::Type::DEVICE (/dev/null): no size, no end to seek to
	std::uint32_t position;
	// as long as it is, on the heap (malloc: the table is zeroed .bss, used
	// before any constructor runs); given back when the record is used again
	char *path;
	std::size_t path_length;

	std::string_view path_view() const;
};

extern PerFile<File> files;	// by open file

File &file_of(const descriptors::OpenFile file);
qos::runtime::stream::Stream &stream_of(const descriptors::OpenFile file);
std::string fs_path(const char *path);
// stat's fields for the entry at path (as fs takes it): its times from
// fs::modified, the same for st_mtime, st_atime and st_ctime (fs keeps one)
int fill_status(const fs::Entry &entry, std::string_view path, struct stat *status);

} // namespace qos::posix::files::detail
