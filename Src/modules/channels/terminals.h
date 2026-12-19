#pragma once
// The module channels' terminals: each is a screen of cells written by its
// terminal emulator (grid.h: what an xterm does, TERM=xterm), as many
// columns and rows as the screen has, with the rows that scrolled off its
// top kept for Shift+PageUp (the last MAX_LINES), its own lock, and, while
// netterm watches it, a copy of what is written. Drawing them is screen.h's;
// what is typed into them, input.h's.

#include "grid.h"
#include "qos/spinlock.h"
#include "qos/modules/channels.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace channels::terminals {

constexpr std::size_t MAX_LINES = 500;	// of scrollback: what Shift+PageUp reaches
constexpr std::uint32_t SCREEN_LINES = 25;	// VGA text's rows
constexpr std::uint32_t SCREEN_COLUMNS = 80;
constexpr std::size_t MAX_WATCHED = 16384;	// written and not taken yet: the oldest is dropped

struct Terminal {
	grid::Grid grid{SCREEN_COLUMNS, SCREEN_LINES};
	std::deque<std::vector<grid::Cell>> scrollback;	// oldest first
	std::size_t scrolled_back = 0;	// rows the view is back from the screen's
	bool is_application_cursor = false;	// the grid's DECCKM, for input without this lock (atomic)
	qos::SpinLock lock;	// this terminal's; taken before the screen's
	// A copy of what is written to it, kept once watched (netterm: a
	// remote terminal's server sends it on; take_output hands it out)
	bool is_watched = false;
	std::string watched_output;
};

// Make the terminals
bool init();

// Terminal index, nullptr past the last (or before init)
Terminal *get(std::uint32_t index);

// Write text to terminal index through its emulator, the watched copy (as
// written), and the screen if it shows it; what the emulator answers
// (cursor position reports) goes to its input as if typed
void write(std::uint32_t index, std::string_view text);

// Output from a program, or input's echo: terminal 0 through QKernel's
// debug::print (also to the serial port, then back here through
// console_write: write(0, ...)), the others straight to write
void output(std::uint32_t index, std::string_view text);

// Every terminal as large as the screen now is (its lock taken: the
// screen's must not be held)
void resize_all(std::uint32_t columns, std::uint32_t rows);

// '\n' in what is written starts the line too (ONLCR: MODE_NL_TO_CRNL)
void set_newline_returns(std::uint32_t index, bool is_on);

// Whether the program asked for application cursor keys (DECCKM)
bool is_application_cursor(std::uint32_t index);

// netterm's side: keep a copy of what is written from now on; move what
// was kept into out (how much)
bool watch(std::uint32_t index);
std::uint32_t take_output(std::uint32_t index, std::span<char> out);

} // namespace channels::terminals
