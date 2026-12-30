#pragma once
// Paths of libposix as the module fs takes them (paths.cpp)

#include "qos/modules/fs.h"

#include <optional>
#include <string>
#include <string_view>

namespace qos::posix::paths {

// The working directory (qos::runtime::paths::working_directory)
std::string working_directory();

// A POSIX path as fs takes it (qos::runtime::paths::fs_path: from the
// working directory, "." and ".." worked out). The first call mounts the layers every POSIX program gets
// (Docs/FsLayers.md): tmp in memory, proc (the program: proc/self/exe),
// dev (the devices).
std::string fs_path(std::string_view path);

// Why fs::status finds nothing at path (as fs takes it): ENOENT, or EACCES if a
// directory on the way isn't the program's to go through
int why_missing(std::string_view path);

// Why making path (a file or a directory, as fs takes it) failed: ENOENT
// if no directory holds it, EACCES if that directory isn't the program's to
// change (fs::access) or a layer
// that makes nothing (proc, dev), else ENOSPC (the directory or the
// volume is full)
int why_not_made(std::string_view path);

// Whether two paths (as fs takes them) are on different volumes (the QOS
// file system, FAT, a layer): a rename between them is EXDEV
bool are_on_different_volumes(std::string_view a, std::string_view b);

// Links followed at most this often for one path (then ELOOP)
constexpr int MAX_LINKS = 8;

// Where a path leads
struct Followed {
	std::string path;	// as fs takes it
	std::optional<fs::Entry> entry;	// what is there (fs::status, so don't ask again); none if nothing
};

// A path as fs takes it with the link it names followed, as open and stat
// do: while it is a link, its target (from the root, as fs takes it) in
// its place; nothing after MAX_LINKS. Only the whole path is followed: links
// lead to files (proc/self/exe), none sits in the middle of a path.
std::optional<Followed> follow(std::string_view path);

// Whether path names a stream between programs (fs::STREAMS), there or not
bool is_in_streams(std::string_view path);

} // namespace qos::posix::paths
