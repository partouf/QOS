#pragma once
// The module channels' input: what is typed into each terminal, from
// QKernel's keyboard events (each for the terminal shown when it was
// typed) or injected by netterm, kept for the program that reads the
// terminal. Each terminal has modes (channels.h: MODE_CANONICAL, MODE_ECHO,
// MODE_CR_TO_NL): canonical, lines typed with echo and Backspace; raw,
// every key as the bytes an xterm sends (key_sequences.h). Its state has a
// lock of its own, taken before the connection table's and a terminal's
// (the echo writes to the terminal).

#include "qos/modules/channels.h"

#include <cstdint>
#include <span>

namespace channels::input {

constexpr std::uint32_t NO_TIME_LIMIT = 0xFFFFFFFF;

// Subscribe to the keyboard's events and make each terminal's input
bool init();

// Wait for input in terminal (a whole line, or in raw mode any bytes), at
// most milliseconds (NO_TIME_LIMIT: for good), and give up to data's size
// of it; 0 if nothing came in time, or the program is being ended. Sleeps
// while it waits: a key for this terminal wakes it.
std::uint32_t read(std::uint32_t terminal, std::span<char> data, std::uint32_t milliseconds);

// The keys typed since into their terminals, on the boot processor
// (background): echoed and kept for a program that reads later (typing
// ahead), dropped on a terminal that nobody reads
void take_keys();

// The bytes read would give now without waiting
std::uint32_t available(std::uint32_t terminal);

// Whether Num Lock is on in the terminal: each has its own, on at the start
bool is_num_lock_on(std::uint32_t terminal);

// The terminal's modes; set_mode leaving MODE_CANONICAL hands what is typed
// so far to read
std::uint32_t mode(std::uint32_t terminal);
// by: the program that sets them
void set_mode(std::uint32_t terminal, std::uint32_t modes, std::uint32_t by);

// Back to DEFAULT_MODES on each terminal whose modes program set, as it
// ended (a raw mode it left behind, perhaps by crashing). Not for the
// programs it started that read the same terminal: their end leaves its
// modes alone (Claude Code's raw mode stays as its commands end)
void reset_modes_of(std::uint32_t program);

// Text from elsewhere (netterm): whole lines, or in raw mode the bytes
// (a client's "\r\n" or "\r\0" as one '\r'), never echoed
bool inject(std::uint32_t terminal, std::span<const char> text);

} // namespace channels::input
