// Reading, writing and readiness of a stream of fs (fs::STREAMS) by its
// path, as a shared pipe (pipes.cpp) and a named pipe (fifos.cpp) both have
// them (stream_io.cpp). Before each look the programs that ended meanwhile
// are counted out, so their ends no longer count.
#pragma once

#include <sys/types.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace qos::posix::stream_io {

// What fs::read gives: 0 at the end (no writer left and the stream empty,
// or it is gone), fs::NOT_YET while it is empty and a writer may still write;
// has_writer: this program can write to it itself
std::uint32_t read_once(std::string_view path, std::span<char> into, bool has_writer);

// A read as read() gives it: waits while there is nothing, unless not waits
// (then EAGAIN)
ssize_t read(std::string_view path, std::span<char> into, bool has_writer, bool waits);

// All of from, waiting for room, unless not waits (then what fit, or
// EAGAIN); EPIPE without a reader
ssize_t write(std::string_view path, std::span<const char> from, bool waits);

// poll's POLLIN, or POLLHUP at the end. With nothing in the stream it reads
// ahead into ahead (the caller's buffer, empty until now: ahead_count 0),
// which is what learns of the end; ahead_count gets what was read.
short read_readiness(std::string_view path, std::span<char> ahead, std::size_t &ahead_count, bool has_writer,
	short events);

// poll's POLLOUT when a piece (fs::STREAM_PIECE) fits, POLLERR without a reader
short write_readiness(std::string_view path, short events);

} // namespace qos::posix::stream_io
