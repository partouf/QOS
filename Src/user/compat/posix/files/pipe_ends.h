// A pipe's end (pipes.h) or a named pipe (fifos.h) as the standard stream
// of a program this one starts (posix_spawn; bin/linux's exec of a QOS
// program): the stream of fs it goes through, which the program is
// connected to by its path (channels::connect_file), as RUN takes it
// (pipe_ends.cpp)
#pragma once

#include "descriptors.h"

#include <optional>
#include <string>
#include <vector>

namespace qos::posix::pipe_ends {

// error 0: path is the stream; else an errno value, as posix_spawn returns
// them: ENOTSUP for the wrong end (fd 0 reads, 1 and 2 write), EAGAIN when
// fs has no room for another stream
struct Placed {
	int error;
	std::string path;
};

// For standard stream fd (0 to 2) leading to file; nullopt if file is
// neither kind. A pipe is shared now (pipes::share): its end goes into
// handed, for hand_back after the start. A reading end that can only read
// its end (pipes::is_finished) is /dev/null instead, not shared.
std::optional<Placed> place(int fd, descriptors::OpenFile file, std::vector<descriptors::OpenFile> &handed);

// After that start: whether the program got the ends (started)
void hand_back(const std::vector<descriptors::OpenFile> &handed, bool started);

} // namespace qos::posix::pipe_ends
