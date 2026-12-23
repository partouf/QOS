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

// Whether that reading end can only ever read its end: the pipe never went
// to another program, its writing end is closed and nothing is left in it
// (a started program given it reads what /dev/null gives)
bool is_finished(descriptors::OpenFile file);

// Before a copy of this program (fork): every pipe shared and the ends this
// program has held in fs, so the copy has them as ends of the same stream;
// false if fs has no room for a stream or a hold (what was done stays: the
// pipes work as before, shared)
bool prepare_for_copy();

// After starting a program: whether it got this end (was_given). A pipe
// with an end that neither this program nor a started one has is told so
// here, so each end shared must come back, also if nothing started.
void shared(descriptors::OpenFile file, bool was_given);

} // namespace qos::posix::pipes
