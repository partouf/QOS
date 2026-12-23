#pragma once

// Advisory file locks (file_locks.cpp) on the module fs's lock table
// (fs::lock, qos/modules/fs.h): fcntl's F_GETLK, F_SETLK and F_SETLKW (the
// program's own, owner id 0: every close of a descriptor of the file drops
// them), flock (the open file's: shared by its descriptors, dropped with
// its last close) and lockf (on fcntl's). Waiting is fs's
// (fs::wait_for_lock).
#include <fcntl.h>

namespace qos::posix::files::locks {

// fcntl(fd, request, lock) for F_GETLK, F_SETLK and F_SETLKW
int control(int fd, int request, struct flock *lock);

// flock(fd, operation)
int whole_file(int fd, int operation);

} // namespace qos::posix::files::locks
