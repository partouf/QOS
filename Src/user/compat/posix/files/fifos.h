#pragma once

// A stream of fs (fs::STREAMS) opened by its path, as a Linux program opens
// a named pipe (FIFO): mplayer's -input file=. The ends it was opened for
// are held in fs (fs::hold: O_RDONLY the reading end, O_WRONLY the writing
// end, O_RDWR both, as Linux has it), so the other side sees them, and
// given back when it is closed or the program ends.
#include "descriptors.h"

#include <string_view>

namespace qos::posix::fifos {

extern const descriptors::Operations OPERATIONS;

// A descriptor for the stream at path (made already, of this program's
// family); access O_RDONLY, O_WRONLY or O_RDWR; -1 with errno if not
int open(std::string_view path, int access, int flags);

} // namespace qos::posix::fifos
