// Two kinds of the descriptor table: the standard streams and files on fs;
// their operations, which STANDARD_OPERATIONS and FILE_OPERATIONS list
// (file_kinds.cpp)
#pragma once

#include "files/detail/file_record.h"

#include <sys/stat.h>
#include <sys/types.h>

#include <span>

namespace qos::posix::files::detail {

namespace descriptors = qos::posix::descriptors;

bool is_terminal(const descriptors::OpenFile number);
ssize_t standard_read(const descriptors::OpenFile number, const std::span<char> into);
ssize_t standard_write(const descriptors::OpenFile number, const std::span<const char> from);
int standard_close(descriptors::OpenFile);
int standard_status(const descriptors::OpenFile number, struct stat *status);
int standard_access_mode(const descriptors::OpenFile number);
short standard_readiness(const descriptors::OpenFile number, const short events);
ssize_t file_read(const descriptors::OpenFile number, const std::span<char> into);
ssize_t file_write(const descriptors::OpenFile number, const std::span<const char> from);
int file_close(descriptors::OpenFile);
off_t file_seek(const descriptors::OpenFile number, const off_t offset, const int whence);
int file_status(const descriptors::OpenFile number, struct stat *status);
int file_access_mode(const descriptors::OpenFile number);
short file_readiness(descriptors::OpenFile, const short events);

} // namespace qos::posix::files::detail
