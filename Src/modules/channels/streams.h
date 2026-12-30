#pragma once
// The calling program's channels as streams (streams.cpp): written to and
// read from wherever its connection leads (connections.h): a terminal, a
// file (through fs, at the position its entry in files.h keeps, shared
// with any other program's connection to it), or the default
// (OUT and ERR to terminal 0, IN nothing). Channels are indices here
// (0 .. COUNT - 1).
#include "input.h"

#include <cstdint>
#include <optional>
#include <span>

namespace channels::streams {

// The connections of programs that ended forgotten, and a terminal whose
// reader went with them back to its default modes (for the next program);
// every export calls it first
void forget_ended();

// Bytes written or read; 0 if nothing can be (no such channel, the console's
// IN). A stream of fs: write waits until all of it went in, or gives
// BROKEN if nobody reads it any more; read waits as from a terminal, 0 is
// its end.
std::uint32_t write(std::uint32_t channel, std::span<const char> data);
// From a terminal or a stream: waits at most milliseconds (input::NO_TIME_LIMIT: for good)
std::uint32_t read(std::uint32_t channel, std::span<char> data, std::uint32_t milliseconds);

// The terminal the channel leads to; nothing for a file or IN by default
std::optional<std::uint32_t> terminal_of(std::uint32_t channel);	// the calling program's
std::optional<std::uint32_t> terminal_of(std::uint32_t program, std::uint32_t channel);

} // namespace channels::streams
