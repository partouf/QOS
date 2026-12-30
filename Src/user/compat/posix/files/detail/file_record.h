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
	std::uint64_t position;
	// as long as it is, on the heap (malloc: the table is zeroed .bss, used
	// before any constructor runs); given back when the record is used again
	char *path;
	std::size_t path_length;
	// unlinked while open: path is a hidden name it was moved to, removed
	// with the last close (move_open_away)
	bool is_unlinked;

	std::string_view path_view() const;
	void set_path(std::string_view name);	// without memory it keeps the old one
};

extern PerFile<File> files;	// by open file

File &file_of(const descriptors::OpenFile file);
qos::runtime::stream::Stream &stream_of(const descriptors::OpenFile file);
std::string fs_path(const char *path);

// unlink of a file that is still open: as on Unix, it lives on, nameless,
// until its last close. Moved to a hidden name in its directory (".u" and a
// number: short enough for every volume), every open file of it following;
// whether one was open (else unlink removes it)
bool move_open_away(std::string_view name);
// Mode and owner of what name (as fs takes it) is itself: 0, or -1 with
// errno. A volume that keeps none (QOS's own, FAT) takes the x bits as
// fs::EXECUTABLE, and any owner without keeping it (chown, files.cpp)
int change_mode(const std::string &name, mode_t mode);
int change_owner(const std::string &name, uid_t user, gid_t group);
// What name was just made with, as open and mkdir got it: less umask's bits
void give_mode(const std::string &name, mode_t mode);
// stat's fields for the entry at path (as fs takes it): its times from
// fs::modified, the same for st_mtime, st_atime and st_ctime (fs keeps one);
// st_ino from the path (file_record.cpp, inode_of)
int fill_status(const fs::Entry &entry, std::string_view path, struct stat *status);

} // namespace qos::posix::files::detail
