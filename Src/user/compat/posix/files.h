#pragma once

// The kinds of descriptor files.cpp has: the standard streams (0, 1, 2:
// the runtime's streams) and files (on the module fs)
#include "descriptors.h"

namespace qos::posix::files {

extern const descriptors::Operations STANDARD_OPERATIONS;
extern const descriptors::Operations FILE_OPERATIONS;

} // namespace qos::posix::files
