#pragma once

// The kinds of descriptor files.cpp has: the standard streams (0, 1, 2:
// the runtime's streams) and files (on the module fs)
#include "descriptors.h"

#include <sys/types.h>

#include <cstdint>
#include <string_view>

namespace qos::posix::files {

extern const descriptors::Operations STANDARD_OPERATIONS;
extern const descriptors::Operations FILE_OPERATIONS;

// The file an open file of the kind FILE_OPERATIONS is, to lead another
// program's standard stream to it
struct Place {
	std::string_view path;	// as fs takes it; valid while the file is open
	std::uint32_t position;
	bool is_appending;
	bool is_device;
};
Place place_of(descriptors::OpenFile file);

// Whether chown's user and group leave a file as every file is: root's (0,
// or -1 for unchanged)
bool is_root_owner(uid_t user, gid_t group);

} // namespace qos::posix::files
