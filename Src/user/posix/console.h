#pragma once

// libposix's stdin, stdout and stderr (console.cpp), for the rest of
// libposix

namespace qos::posix::console {

// Hand what the stderr FILE holds (the part of a line) to the stream
void flush();

} // namespace qos::posix::console
