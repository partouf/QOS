#pragma once
// The module channels' terminals, as text: each keeps the last MAX_LINES
// lines written to it (a std::deque<std::string>: the newest line may be
// unfinished), with its own lock, and, while netterm watches it, a copy of
// what is written. A cursor is where the next character goes: normally the
// end of the newest line, but escape sequences (escape_sequences.h: cursor
// up, down, back and forward, position, erase) move it into the lines on
// the screen, and what is written there replaces what was (as FTXUI
// redraws in place). Drawing them is screen.h's; what is typed into them,
// input.h's.

#include "escape_sequences.h"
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
	std::size_t cursor_line_back = 0;	// the cursor's line: 0 the newest, 1 the one before, ...
	std::size_t cursor_column = 0;	// in that line (past its end: spaces are put in between)
	bool is_cursor_shown = true;	// CSI ?25 l hides it (the screen's hardware cursor), CSI ?25 h shows it
	escape_sequences::Parser parser;	// in the middle of a sequence between writes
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

// Write text to terminal index at its cursor: its lines ('\n' to the start
// of the next line, a new one after the newest; '\r' to the start of the
// line; '\b' takes the last character at the end of the newest line, else
// moves back; '\f' starts a new page: every line gone; escape sequences as
// above), the watched copy (as written, sequences included), and the
// screen if it shows it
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
