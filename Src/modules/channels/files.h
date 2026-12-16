#pragma once
// The files the module channels' connections lead to (files.cpp): one entry
// per opened file, which every connection to it shares, with the position
// the next byte is written or read at. A program started by another takes
// its caller's file streams as they are (channels::inherit): both then
// write one after the other instead of over each other. An entry goes when
// its last connection does. One lock, held only to change entries, never
// during fs (the connection table's lock may be held around it: that one
// first). An entry for a stream of fs (fs::STREAMS) is one end of it: the
// last release gives that back (fs::disconnect, memory only, so also with
// the table's lock held).

#include <cstdint>
#include <optional>
#include <string_view>

#include "qos/modules/fs.h"

namespace channels::files {

constexpr std::uint32_t MAX_PATH = 64;

// A new entry for path at offset, held once; nothing if the table is full
// or the path too long
std::optional<std::uint32_t> open(std::string_view path, std::uint32_t offset);
// The same for a stream, of which the caller has connected this end
std::optional<std::uint32_t> open_stream(std::string_view path, fs::StreamEnd end);
bool is_stream(std::uint32_t file);
void hold(std::uint32_t file);		// one more connection uses it
void release(std::uint32_t file);	// one fewer; the last frees it

// The file's path (it doesn't change while the entry is held)
std::string_view path(std::uint32_t file);

// Where the next count bytes go: the position, moved count on at once, so
// another writer goes after them
std::uint32_t reserve(std::uint32_t file, std::uint32_t count);
// For reading: the position now, and after reading count bytes from start
// the position moved past them (unless another reader moved it further)
std::uint32_t position(std::uint32_t file);
void advance(std::uint32_t file, std::uint32_t start, std::uint32_t count);

} // namespace channels::files
