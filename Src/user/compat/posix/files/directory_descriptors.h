#pragma once

// Directories opened as descriptors (open(dir, O_RDONLY), O_DIRECTORY,
// O_PATH), as the port libarchive walks a tree: the directory's path, kept
// by the descriptor, for the *at calls (at_functions.cpp), fchdir, fstat
// and fdopendir. Reading one is EISDIR; it holds nothing in fs, so the
// directory may still be renamed or removed while it is open (the
// descriptor then names what is at its path).
#include "descriptors.h"

#include <optional>
#include <string>
#include <string_view>

namespace qos::posix::directory_descriptors {

extern const descriptors::Operations OPERATIONS;

// A descriptor for the directory at path (as fs takes it; "" the root);
// -1 with errno if not
int open(std::string_view path);

// The path of the directory fd stands for, as fs takes it; nothing if fd
// isn't a directory descriptor
std::optional<std::string_view> path_of(int fd);

// path taken from dirfd, as the *at calls take it: an absolute path or
// AT_FDCWD's as they are, else from dirfd's directory (as an absolute
// path); nothing with errno (EFAULT, EBADF, ENOTDIR, ENOENT for "") if it
// can't be
std::optional<std::string> path_from(int dirfd, const char *path);

} // namespace qos::posix::directory_descriptors
