// Who may change what in the file system: a program changes files and
// directories of its own group or a higher number (qos/modules/fs.h), only
// the system's and the modules' groups mark a module (permissions.cpp)
#pragma once

#include <cstdint>
#include <string_view>

namespace fs::permissions {

// The calling program's group (programs::group: GROUP_SYSTEM for the
// kernel and modules on their own)
std::uint32_t caller_group();

// Whether the caller may change what is at path: nothing (it would be
// made), or a file of the caller's group or one of a higher number
bool may_change(std::string_view path);

// Whether the caller may add, remove or rename entries in the directory
// that holds path: one of its group or a higher number. Under a mount
// point the layer decides (tmp is the program's own).
bool may_change_directory_of(std::string_view path);

// Whether the caller may set these flags: only the system's and the
// modules' groups mark a file as a module (QKernel loads only those of
// groups 0 and 1 anyway)
bool may_set(std::uint32_t flags);

} // namespace fs::permissions
