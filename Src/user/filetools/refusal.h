#pragma once
// What the file programs of sbin (mkdir, rmdir, rm, mv, cp, touch) share:
// paths as fs takes them, why fs refused a change (it says only yes or
// no: the reasons it has are worked out again from what it tells), and
// their error lines, "PROGRAM: PATH: reason" on the standard error.
#include "qos/modules/fs.h"

#include <optional>
#include <string>
#include <string_view>

namespace filetools {

// The directory path is in, as fs takes it ("" for the root)
std::string_view directory_of(std::string_view path);

// The path of path's last name in directory ("a/b" in "c": "c/b")
std::string path_in(std::string_view directory, std::string_view path);

// The volume path is on: the name of the mount point it is under ("data"),
// "" for the root's
std::string volume_of(std::string_view path);

// What is at path; nothing if nothing is
std::optional<fs::Entry> status_of(std::string_view path);

// Why fs would refuse to change what is at path (write, remove, rename,
// set its flags): a core file, or of a clearance this program may not change
std::optional<std::string> why_unchangeable(std::string_view path);

// Why fs would refuse to make, remove or rename something in path's
// directory: there is none, it is a file, or of a clearance this program may
// not change
std::optional<std::string> why_directory_unchangeable(std::string_view path);

// Whether path can't even be looked at: a directory on the way isn't this
// program's to go through
bool is_out_of_reach(std::string_view path);

// Why nothing was found at path: that, or no such file
std::string why_not_found(std::string_view path);

// The first of the two above that applies
std::optional<std::string> why_refused(std::string_view path);

// Why fs didn't remove the directory at path: not empty, a mount point,
// on QOS's own volume (which keeps its directories), or as why_refused
std::string why_directory_not_removed(std::string_view path);

// "/path" for a message
std::string shown(std::string_view path);

// "program: given: reason" on the standard error
void report(std::string_view program, std::string_view given, std::string_view reason);

} // namespace filetools
