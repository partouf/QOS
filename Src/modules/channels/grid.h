#pragma once
// A terminal's screen as a grid of cells, and the terminal emulator that
// writes into it: what the build machine's xterm terminfo entry promises
// (TERM=xterm; Docs/Ncurses.md), a subset of xterm's control sequences:
//   - controls: CR, LF (and VT), BS, HT, BEL; FF clears the screen (QOS's
//     own: a new page); LF starts the line too while newline_returns (as
//     a terminal's ONLCR: QOS's programs write "\n")
//   - ESC 7 / 8 (save, restore the cursor), ESC M (reverse index), ESC D,
//     ESC E, ESC H (a tab stop), ESC c (reset), ESC ( 0 / B (line drawing,
//     ASCII), ESC = / > (keypad: nothing to do here); OSC and DCS strings
//     are read and dropped
//   - CSI: A B C D E F G ` H f d (cursor), J K X (erase), @ P (insert,
//     delete characters), L M (insert, delete lines), S T (scroll), r
//     (scroll region), b (repeat), g (tab stops), m (attributes: bold,
//     blink, reverse, invisible, 8 + 8 bright colours), n (6: cursor
//     position report, 5: status, answered through replies), h / l (4:
//     insert mode; private: 1 application cursor keys, 7 auto-wrap, 25
//     cursor shown, 47 / 1047 / 1049 alternate screen, 1048 cursor saved),
//     s / u (save, restore), ! p (soft reset); others read whole and
//     dropped
//   - auto-wrap as xterm's (am, xenl: the wrap waits for the next
//     character), background colour erase (bce).
// A cell is as VGA text has it: the character (code page 437) in the low
// byte, its colours in the high one. Pure: bytes in, cells out; host
// tests: tools/tests/grid_test.cpp.

#include "unicode.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace channels::grid {

using Cell = std::uint16_t;
constexpr std::uint8_t NORMAL = 0x07;	// light grey on black
constexpr Cell BLANK = (NORMAL << 8) | ' ';

class Grid {
public:
	Grid(std::uint32_t columns, std::uint32_t rows);

	// The program's output
	void write(std::string_view bytes);
	// Another size: the rows around the cursor stay, those above it that no
	// longer fit go to scrolled_off
	void resize(std::uint32_t columns, std::uint32_t rows);
	// Everything blank, the cursor home, as at the start
	void reset();
	// cells (row after row) as the screen, the cursor at cursor (row *
	// columns + column): QKernel's screen when channels takes it
	void load(const std::vector<Cell> &cells, std::uint32_t cursor);

	std::uint32_t columns() const { return columns_; }
	std::uint32_t rows() const { return rows_; }
	Cell cell(const std::uint32_t column, const std::uint32_t row) const { return screen()[row * columns_ + column]; }
	std::uint32_t cursor_column() const { return column_; }
	std::uint32_t cursor_row() const { return row_; }
	bool is_cursor_shown() const { return is_cursor_shown_; }
	bool is_application_cursor() const { return is_application_cursor_; }	// DECCKM: the input side's keys
	bool is_alternate() const { return is_alternate_; }

	// Output's '\n' starts the line too (ONLCR; on at the start)
	void set_newline_returns(bool is_on) { newline_returns_ = is_on; }

	// Rows that scrolled off the top of the main screen (the whole screen
	// scrolling), oldest first: the terminal's scrollback; taken out
	std::vector<std::vector<Cell>> take_scrolled_off();
	// Answers to the program (cursor position reports): what it reads as if
	// typed; taken out
	std::string take_replies();

private:
	enum class State : std::uint8_t { TEXT, ESCAPE, CHARSET, CONTROL, STRING, STRING_ESCAPE };
	static constexpr std::uint32_t MOST_VALUE = 9999;	// a parameter's: more is the same (no screen is so big)

	struct Saved {
		std::uint32_t column = 0, row = 0;
		std::uint8_t foreground = 7, background = 0;
		bool is_bold = false, is_blink = false, is_reverse = false, is_hidden = false;
		bool is_line_drawing = false;
	};

	const std::vector<Cell> &screen() const { return is_alternate_ ? alternate_ : main_; }
	std::vector<Cell> &screen() { return is_alternate_ ? alternate_ : main_; }
	Cell &at(std::uint32_t column, std::uint32_t row) { return screen()[row * columns_ + column]; }

	void feed(char byte);
	void control(char byte);
	void escape(char final_byte);
	void sequence(char final_byte);
	void attributes();
	void set_mode(bool is_on);
	void print(unsigned char character);

	std::uint32_t parameter(std::uint32_t index, std::uint32_t if_none) const;
	std::uint8_t colours() const;
	Cell erased() const;	// a blank with the background colour (bce)
	void blank(std::uint32_t row, std::uint32_t from, std::uint32_t to);	// [from, to) of row
	void line_feed();
	void reverse_index();
	void scroll_up(std::uint32_t top, std::uint32_t bottom, std::uint32_t count);
	void scroll_down(std::uint32_t top, std::uint32_t bottom, std::uint32_t count);
	void move_to(std::uint32_t column, std::uint32_t row);
	void save_cursor();
	void restore_cursor();
	void switch_screen(bool to_alternate);
	void reset_tabs();
	void soft_reset();

	std::uint32_t columns_;
	std::uint32_t rows_;
	std::vector<Cell> main_;
	std::vector<Cell> alternate_;
	bool is_alternate_ = false;
	std::vector<bool> tab_stops_;
	std::uint32_t column_ = 0;
	std::uint32_t row_ = 0;
	bool is_wrap_pending_ = false;
	std::uint32_t top_ = 0;	// the scroll region, rows top_ .. bottom_
	std::uint32_t bottom_;
	// the attributes of what is written: ANSI colours 0..7 (foreground 8..15 bright)
	std::uint8_t foreground_ = 7;
	std::uint8_t background_ = 0;
	bool is_bold_ = false;
	bool is_blink_ = false;
	bool is_reverse_ = false;
	bool is_hidden_ = false;
	bool is_line_drawing_ = false;	// G0 is the VT100 special graphics
	unicode::Utf8Reader utf_8_;	// a character whose bytes came in more than one write
	bool is_auto_wrap_ = true;
	bool is_insert_ = false;
	bool is_cursor_shown_ = true;
	bool is_application_cursor_ = false;
	bool newline_returns_ = true;
	unsigned char last_printed_ = ' ';
	Saved saved_main_;
	Saved saved_alternate_;
	// the sequence being read
	State state_ = State::TEXT;
	std::vector<std::uint32_t> parameters_;	// as many as the sequence has
	char prefix_ = 0;	// '?', '>', '<', '=' after CSI
	char intermediate_ = 0;	// ' ', '!', '$', ... before the final byte
	std::vector<std::vector<Cell>> scrolled_off_;
	std::string replies_;
};

} // namespace channels::grid
