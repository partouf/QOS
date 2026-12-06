#pragma once

// The interface of the ring 0 module channels (Src/modules/channels/):
// where a program's standard streams lead. Plain C++: it needs nothing from
// QOS.
//
// Every program has three channels: IN (0), OUT (1) and ERR (2). A program
// writes and reads its own (programs use qos::runtime::stream::out(), err() and
// in(), qos/runtime/stream.h, which call write() and read()). Where a channel leads
// is decided by whoever starts the program, before it runs
// (connect_console, connect_file; modules and QKernel only): by default
// OUT and ERR go to the screen and IN gives nothing (no keyboard yet).
// What goes to the screen also goes to the serial port, as all screen
// output does (in QEMU ./run.sh writes it to serial.log); what goes to a
// file doesn't. A
// file must exist; writing goes through the module fs, so it can only grow
// up to the end of its sectors.
//
// The module forgets a program's connections when it ends
// (programs::ENDED).

#include <cstdint>
#include <span>
#include <string_view>

namespace channels {

constexpr std::uint32_t IN = 0;
constexpr std::uint32_t OUT = 1;
constexpr std::uint32_t ERR = 2;
constexpr std::uint32_t COUNT = 3;

// channels::write(channel, data) -> how many bytes of data the calling
// program's channel took: all of it, fewer if a file is full, 0 for IN or
// an unknown channel
std::uint32_t write(std::uint32_t channel, std::span<const char> data);

// channels::read(channel, data) -> how many bytes were read into data from
// the calling program's channel: 0 at the end (and always from the screen)
std::uint32_t read(std::uint32_t channel, std::span<char> data);

// channels::connect_console(program, channel) -> whether that program's
// channel now leads to the screen (the default for OUT and ERR). Modules
// only.
bool connect_console(std::uint32_t program, std::uint32_t channel);

// channels::connect_file(program, channel, path, append) -> whether that
// program's channel now leads to the file at path: OUT and ERR write from
// its end (append) or from its start, over what is there (the size doesn't
// shrink: fs can't truncate yet); IN reads from its start (append doesn't
// apply). False if the file doesn't exist, the path is longer than
// 64 characters, or the table is full. Modules only.
bool connect_file(std::uint32_t program, std::uint32_t channel, std::string_view path, bool append);

} // namespace channels
