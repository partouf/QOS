#pragma once

// The kinds of descriptor pipes.cpp has, a pipe's two ends, and handing one
// to another program (posix_spawn)
#include "descriptors.h"

#include <string>

namespace qos::posix::pipes {

extern const descriptors::Operations READ_END_OPERATIONS;
extern const descriptors::Operations WRITE_END_OPERATIONS;

// The stream of fs (fs::STREAMS) the pipe that file is an end of goes
// through from now on, for a program's standard stream to be led to; empty
// if there is no room for another
std::string share(descriptors::OpenFile file);

// After starting a program: whether it got this end (was_given). A pipe
// with an end that neither this program nor a started one has is told so
// here, so each end shared must come back, also if nothing started.
void shared(descriptors::OpenFile file, bool was_given);

} // namespace qos::posix::pipes
