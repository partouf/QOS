// Open directories: Linux opens one as a file and lists it by its
// descriptor (getdents64), QOS's C library only by path. Each has a
// descriptor of the C library's (on /dev/null), so that its number is
// nobody else's; what it stands for is kept here.
#pragma once

#include <cstdint>
#include <string>

namespace linux_layer::directories {

// path's directory, opened: its descriptor, or minus an error (ENOENT,
// ENOTDIR, ...)
std::int32_t open(const char *path, int flags, bool is_only_path);

bool is_open(int descriptor);

// The absolute path of that open directory
const std::string &path_of(int descriptor);

// path as it is meant with descriptor (one of these, or anything else: then
// as it is), for the *at calls
std::string resolve(int descriptor, const char *path);

// Entries from where the last call stopped, as many as fit, in Linux's
// layout (struct linux_dirent64): their bytes, 0 at the end. The list is
// made at the first call: files removed or made meanwhile don't shift it.
std::int32_t list(int descriptor, char *into, std::uint32_t size);

// Back to the entry at position (a d_off, 0: the first, listed anew)
std::int32_t seek(int descriptor, std::int64_t position);

// copy leads to descriptor's directory too (dup), with the same position
void copy(int descriptor, int copy);

// Forget it (its descriptor is closed by the caller)
void forget(int descriptor);

} // namespace linux_layer::directories
