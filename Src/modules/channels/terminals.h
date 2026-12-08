#pragma once
// The module channels' terminals, as text: each keeps the last MAX_LINES
// lines written to it (a std::deque<std::string>: the newest line may be
// unfinished), with its own lock, and, while netterm watches it, a copy of
// what is written. Drawing them is screen.h's; what is typed into them,
// input.h's.

#include "qos/spinlock.h"
#include "qos/modules/channels.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <span>
#include <string>
#include <string_view>

namespace channels::terminals {

constexpr std::size_t MAX_LINES = 500;
constexpr std::uint32_t SCREEN_LINES = 25;
constexpr std::size_t MAX_WATCHED = 16384;	// written and not taken yet: the oldest is dropped

struct Terminal {
	std::deque<std::string> lines{std::string{}};	// at least one: the last is unfinished (no '\n' yet)
	std::uint32_t lines_per_screen = SCREEN_LINES;
	std::size_t scrolled_back = 0;	// lines between the last one shown and the newest
	qos::SpinLock lock;	// this terminal's; taken before the screen's
	// A copy of what is written to it, kept once watched (netterm: a
	// remote terminal's server sends it on; take_output hands it out)
	bool is_watched = false;
	std::string watched_output;
};

// Make the terminals (a module has no global constructors)
bool init();

// Terminal index, nullptr past the last (or before init)
Terminal *get(std::uint32_t index);

// Write text to terminal index: its lines ('\n' ends the line, '\r' clears
// the unfinished one, '\b' takes its last character, '\f' starts a new
// page: every line gone), the watched copy, and the screen if it shows it
void write(std::uint32_t index, std::string_view text);

// Output from a program, or input's echo: terminal 0 through QKernel's
// debug::print (also to the serial port, then back here through
// console_write: write(0, ...)), the others straight to write
void output(std::uint32_t index, std::string_view text);

// netterm's side: keep a copy of what is written from now on; move what
// was kept into out (how much)
bool watch(std::uint32_t index);
std::uint32_t take_output(std::uint32_t index, std::span<char> out);

} // namespace channels::terminals
