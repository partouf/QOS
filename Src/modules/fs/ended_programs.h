#pragma once
// What fs lets go of as soon as a program ends (ended_programs.cpp): its
// local sockets' handles and its file locks, in the boot processor's
// background work (a mailbox on programs::TOPIC), so that the other side
// of a socket and a program waiting for a lock learn of it within a tick.
// Its mounts and stream ends go at the next export instead (mounts.h).

namespace fs::ended_programs {

// The mailbox and the background work; false if either is missing (then
// an ended program's handles and locks stay)
bool start();

} // namespace fs::ended_programs
