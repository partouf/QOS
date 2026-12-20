// A terminal's screen and its emulator (see grid.h)
#include "grid.h"

#include <algorithm>
#include <string>
#include <utility>

namespace channels::grid::detail {

constexpr char ESC = 0x1B;
constexpr std::uint32_t TAB_WIDTH = 8;

// ANSI's colour numbers (red 1, blue 4) as VGA's (blue 1, red 4)
constexpr std::uint8_t VGA_OF_ANSI[8] = {0, 4, 2, 6, 1, 5, 3, 7};

// The VT100 special graphics characters 0x5F..0x7E (ESC ( 0) in code page 437
constexpr unsigned char LINE_DRAWING[32] = {
	' ',	// _ blank
	0x04,	// ` diamond
	0xB1,	// a checkerboard
	0x09, 0x0C, 0x0D, 0x0A,	// b..e: HT FF CR LF symbols, shown as their codes
	0xF8,	// f degree
	0xF1,	// g plus/minus
	0x0A,	// h NL symbol
	0x0B,	// i VT symbol
	0xD9,	// j lower right corner
	0xBF,	// k upper right corner
	0xDA,	// l upper left corner
	0xC0,	// m lower left corner
	0xC5,	// n crossing
	0xC4, 0xC4, 0xC4, 0xC4, 0xC4,	// o..s: horizontal lines (scan 1..9)
	0xC3,	// t left tee
	0xB4,	// u right tee
	0xC1,	// v bottom tee
	0xC2,	// w top tee
	0xB3,	// x vertical line
	0xF3,	// y less than or equal
	0xF2,	// z greater than or equal
	0xE3,	// { pi
	0xD8,	// | not equal
	0x9C,	// } pound
	0xFA,	// ~ centred dot
};

Cell cell_of(const unsigned char character, const std::uint8_t colours)
{
	return static_cast<Cell>(colours << 8 | character);
}

} // namespace channels::grid::detail

namespace channels::grid {

Grid::Grid(const std::uint32_t columns, const std::uint32_t rows)
	: columns_{std::max<std::uint32_t>(columns, 1)}, rows_{std::max<std::uint32_t>(rows, 1)}, bottom_{rows_ - 1}
{
	main_.assign(columns_ * rows_, BLANK);
	alternate_.assign(columns_ * rows_, BLANK);
	reset_tabs();
}

void Grid::write(const std::string_view bytes)
{
	for (const char byte : bytes) {
		feed(byte);
	}
}

void Grid::reset()
{
	main_.assign(columns_ * rows_, BLANK);
	alternate_.assign(columns_ * rows_, BLANK);
	is_alternate_ = false;
	column_ = row_ = 0;
	soft_reset();
	is_cursor_shown_ = true;
	is_application_cursor_ = false;
	reset_tabs();
	state_ = State::TEXT;
}

void Grid::load(const std::vector<Cell> &cells, const std::uint32_t cursor)
{
	const auto count = std::min<std::size_t>(cells.size(), main_.size());
	std::copy_n(cells.begin(), count, main_.begin());
	move_to(cursor % columns_, cursor / columns_);
}

void Grid::resize(const std::uint32_t columns, const std::uint32_t rows)
{
	const auto new_columns = std::max<std::uint32_t>(columns, 1);
	const auto new_rows = std::max<std::uint32_t>(rows, 1);
	// the rows above the cursor that don't fit go first (into the scrollback)
	const auto dropped = row_ >= new_rows ? row_ - new_rows + 1 : 0;
	const auto remake = [&](const std::vector<Cell> &old, const bool keeps_dropped) {
		std::vector<Cell> made(new_columns * new_rows, BLANK);
		for (std::uint32_t row = 0; row < rows_; ++row) {
			if (row < dropped) {
				if (keeps_dropped) {
					scrolled_off_.emplace_back(old.begin() + row * columns_, old.begin() + (row + 1) * columns_);
				}
				continue;
			}
			if (row - dropped >= new_rows) {
				break;
			}
			const auto count = std::min(columns_, new_columns);
			std::copy_n(old.begin() + row * columns_, count, made.begin() + (row - dropped) * new_columns);
		}
		return made;
	};
	main_ = remake(main_, true);
	alternate_ = remake(alternate_, false);
	columns_ = new_columns;
	rows_ = new_rows;
	row_ -= dropped;
	column_ = std::min(column_, columns_ - 1);
	is_wrap_pending_ = false;
	top_ = 0;
	bottom_ = rows_ - 1;
	reset_tabs();
}

std::vector<std::vector<Cell>> Grid::take_scrolled_off()
{
	return std::exchange(scrolled_off_, {});
}

std::string Grid::take_replies()
{
	return std::exchange(replies_, {});
}

void Grid::feed(const char byte)
{
	switch (state_) {
	case State::TEXT: {
		const auto step = utf_8_.feed(static_cast<std::uint8_t>(byte));
		for (std::uint32_t i = 0; i < step.stray_count; ++i) {
			print(step.stray[i]);	// not UTF-8: the font's character of that number
		}
		if (!step.character) {
			return;
		}
		const auto character = *step.character;
		if (character == detail::ESC) {
			state_ = State::ESCAPE;
		} else if (character < 0x20 || character == 0x7F) {
			control(static_cast<char>(character));
		} else if (character < 0x80) {
			print(static_cast<unsigned char>(character));
		} else {
			print(unicode::glyph_of(character).value_or('?'));
		}
		return;
	}
	case State::ESCAPE:
		if (byte == '[') {
			state_ = State::CONTROL;
			parameters_.clear();
			prefix_ = 0;
			intermediate_ = 0;
		} else if (byte == ']' || byte == 'P' || byte == '^' || byte == '_' || byte == 'X') {
			state_ = State::STRING;	// OSC, DCS, PM, APC, SOS: to the string terminator
		} else if (byte == '(' || byte == ')' || byte == '*' || byte == '+' || byte == '#' || byte == '%') {
			intermediate_ = byte;
			state_ = State::CHARSET;
		} else {
			state_ = State::TEXT;
			escape(byte);
		}
		return;
	case State::CHARSET:
		if (intermediate_ == '(') {
			is_line_drawing_ = byte == '0';
		}
		state_ = State::TEXT;
		return;
	case State::CONTROL:
		if (byte >= '0' && byte <= '9') {
			if (parameters_.empty()) {
				parameters_.push_back(0);
			}
			auto &value = parameters_.back();
			value = std::min<std::uint32_t>(value * 10 + static_cast<std::uint32_t>(byte - '0'), MOST_VALUE);
		} else if (byte == ';' || byte == ':') {
			if (parameters_.empty()) {
				parameters_.push_back(0);
			}
			parameters_.push_back(0);
		} else if (byte >= 0x3C && byte <= 0x3F) {
			prefix_ = byte;
		} else if (byte >= 0x20 && byte <= 0x2F) {
			intermediate_ = byte;
		} else if (byte >= 0x40 && byte <= 0x7E) {
			state_ = State::TEXT;
			sequence(byte);
		} else if (byte == detail::ESC) {
			state_ = State::ESCAPE;	// cut off: a new one starts
		} else if (static_cast<unsigned char>(byte) < 0x20) {
			control(byte);	// within a sequence, as a terminal does
		}
		return;
	case State::STRING:
		if (byte == 0x07) {
			state_ = State::TEXT;	// BEL ends an OSC as xterm takes it
		} else if (byte == detail::ESC) {
			state_ = State::STRING_ESCAPE;
		}
		return;
	case State::STRING_ESCAPE:
		state_ = byte == '\\' ? State::TEXT : State::STRING;	// ESC \ is the string terminator
		return;
	}
}

void Grid::control(const char byte)
{
	switch (byte) {
	case '\r':
		column_ = 0;
		is_wrap_pending_ = false;
		break;
	case '\n':
	case '\v':
		if (newline_returns_) {
			column_ = 0;
		}
		line_feed();
		break;
	case '\f':
		screen().assign(columns_ * rows_, erased());	// QOS's: a new page
		move_to(0, 0);
		break;
	case '\b':
		if (column_ != 0) {
			--column_;
		}
		is_wrap_pending_ = false;
		break;
	case '\t': {
		auto column = column_ + 1;
		while (column < columns_ - 1 && !tab_stops_[column]) {
			++column;
		}
		column_ = std::min(column, columns_ - 1);
		is_wrap_pending_ = false;
		break;
	}
	default:
		break;	// BEL and the rest: nothing to show
	}
}

void Grid::escape(const char final_byte)
{
	switch (final_byte) {
	case '7': save_cursor(); break;
	case '8': restore_cursor(); break;
	case 'D': line_feed(); break;
	case 'E':
		column_ = 0;
		line_feed();
		break;
	case 'M': reverse_index(); break;
	case 'H': tab_stops_[column_] = true; break;
	case 'c': reset(); break;
	default: break;	// '=' and '>' (keypad), the rest
	}
}

std::uint32_t Grid::parameter(const std::uint32_t index, const std::uint32_t if_none) const
{
	return index < parameters_.size() && parameters_[index] != 0 ? parameters_[index] : if_none;
}

void Grid::sequence(const char final_byte)
{
	if (prefix_ == '?') {
		if (final_byte == 'h' || final_byte == 'l') {
			set_mode(final_byte == 'h');
		}
		return;	// other private ones: nothing to do
	}
	if (prefix_ != 0) {
		return;	// CSI > c and the like: no answer (vim does without)
	}
	if (intermediate_ == '!' && final_byte == 'p') {
		soft_reset();
		return;
	}
	if (intermediate_ != 0) {
		return;	// CSI n SP q (the cursor's shape) and the like
	}
	const auto n = parameter(0, 1);
	switch (final_byte) {
	case 'A': {	// not out of the scroll region from inside it
		const auto highest = row_ >= top_ ? top_ : 0;
		move_to(column_, row_ >= highest + n ? row_ - n : highest);
		break;
	}
	case 'B': {
		const auto lowest = row_ <= bottom_ ? bottom_ : rows_ - 1;
		move_to(column_, std::min(row_ + n, lowest));
		break;
	}
	case 'C': move_to(std::min(column_ + n, columns_ - 1), row_); break;
	case 'D': move_to(column_ > n ? column_ - n : 0, row_); break;
	case 'E': move_to(0, std::min(row_ + n, rows_ - 1)); break;
	case 'F': move_to(0, row_ > n ? row_ - n : 0); break;
	case 'G':
	case '`': move_to(std::min(n, columns_) - 1, row_); break;
	case 'd': move_to(column_, std::min(n, rows_) - 1); break;
	case 'H':
	case 'f': move_to(std::min(parameter(1, 1), columns_) - 1, std::min(n, rows_) - 1); break;
	case 'J': {
		const auto mode = parameter(0, 0);
		if (mode == 0) {
			blank(row_, column_, columns_);
			for (auto row = row_ + 1; row < rows_; ++row) {
				blank(row, 0, columns_);
			}
		} else if (mode == 1) {
			for (std::uint32_t row = 0; row < row_; ++row) {
				blank(row, 0, columns_);
			}
			blank(row_, 0, column_ + 1);
		} else if (mode == 2 || mode == 3) {
			for (std::uint32_t row = 0; row < rows_; ++row) {
				blank(row, 0, columns_);
			}
		}
		is_wrap_pending_ = false;
		break;
	}
	case 'K': {
		const auto mode = parameter(0, 0);
		blank(row_, mode == 0 ? column_ : 0, mode == 1 ? column_ + 1 : columns_);
		is_wrap_pending_ = false;
		break;
	}
	case 'X': blank(row_, column_, std::min(column_ + n, columns_)); is_wrap_pending_ = false; break;
	case '@': {
		const auto count = std::min(n, columns_ - column_);
		auto *line = &at(0, row_);
		std::copy_backward(line + column_, line + columns_ - count, line + columns_);
		std::fill(line + column_, line + column_ + count, erased());
		is_wrap_pending_ = false;
		break;
	}
	case 'P': {
		const auto count = std::min(n, columns_ - column_);
		auto *line = &at(0, row_);
		std::copy(line + column_ + count, line + columns_, line + column_);
		std::fill(line + columns_ - count, line + columns_, erased());
		is_wrap_pending_ = false;
		break;
	}
	case 'L':
		if (row_ >= top_ && row_ <= bottom_) {
			scroll_down(row_, bottom_, n);
			column_ = 0;
		}
		break;
	case 'M':
		if (row_ >= top_ && row_ <= bottom_) {
			scroll_up(row_, bottom_, n);
			column_ = 0;
		}
		break;
	case 'S': scroll_up(top_, bottom_, n); break;
	case 'T': scroll_down(top_, bottom_, n); break;
	case 'b':
		for (std::uint32_t i = 0; i < n; ++i) {
			print(last_printed_);
		}
		break;
	case 'r': {
		const auto top = parameter(0, 1) - 1;
		const auto bottom = std::min(parameter(1, rows_), rows_) - 1;
		if (top < bottom) {
			top_ = top;
			bottom_ = bottom;
			move_to(0, 0);
		}
		break;
	}
	case 'g':
		if (parameter(0, 0) == 0) {
			tab_stops_[column_] = false;
		} else if (parameter(0, 0) == 3) {
			std::fill(tab_stops_.begin(), tab_stops_.end(), false);
		}
		break;
	case 'm': attributes(); break;
	case 'n':
		if (parameter(0, 0) == 6) {
			replies_ += "\x1b[" + std::to_string(row_ + 1) + ";" + std::to_string(column_ + 1) + "R";
		} else if (parameter(0, 0) == 5) {
			replies_ += "\x1b[0n";	// fine
		}
		break;
	case 'h':
	case 'l':
		if (parameter(0, 0) == 4) {
			is_insert_ = final_byte == 'h';
		}
		break;
	case 's': save_cursor(); break;
	case 'u': restore_cursor(); break;
	default: break;	// t (window), c (device attributes), q, ...: nothing
	}
}

void Grid::attributes()
{
	if (parameters_.empty()) {
		parameters_.push_back(0);
	}
	for (std::size_t i = 0; i < parameters_.size(); ++i) {
		const auto value = parameters_[i];
		if (value == 0) {
			foreground_ = 7;
			background_ = 0;
			is_bold_ = is_blink_ = is_reverse_ = is_hidden_ = false;
		} else if (value == 1) {
			is_bold_ = true;
		} else if (value == 5 || value == 6) {
			is_blink_ = true;
		} else if (value == 7) {
			is_reverse_ = true;
		} else if (value == 8) {
			is_hidden_ = true;
		} else if (value == 22) {
			is_bold_ = false;
		} else if (value == 25) {
			is_blink_ = false;
		} else if (value == 27) {
			is_reverse_ = false;
		} else if (value == 28) {
			is_hidden_ = false;
		} else if (value >= 30 && value <= 37) {
			foreground_ = static_cast<std::uint8_t>(value - 30);
		} else if (value == 39) {
			foreground_ = 7;
		} else if (value >= 40 && value <= 47) {
			background_ = static_cast<std::uint8_t>(value - 40);
		} else if (value == 49) {
			background_ = 0;
		} else if (value >= 90 && value <= 97) {
			foreground_ = static_cast<std::uint8_t>(value - 90 + 8);
		} else if (value >= 100 && value <= 107) {
			background_ = static_cast<std::uint8_t>(value - 100);	// VGA has 8 backgrounds
		} else if (value == 38 || value == 48) {
			// 256 colours (5;n) or RGB (2;r;g;b): not here, the parameters skipped
			i += i + 1 < parameters_.size() && parameters_[i + 1] == 5 ? 2 : i + 1 < parameters_.size() && parameters_[i + 1] == 2 ? 4 : 0;
		}
		// 2 (dim), 3 (italic), 4 (underline), 9 and their ends: VGA text can't show them
	}
}

void Grid::set_mode(const bool is_on)
{
	for (const auto mode : parameters_) {
		switch (mode) {
		case 1: is_application_cursor_ = is_on; break;
		case 7: is_auto_wrap_ = is_on; is_wrap_pending_ = false; break;
		case 25: is_cursor_shown_ = is_on; break;
		case 47:
		case 1047:
			switch_screen(is_on);
			break;
		case 1048:
			is_on ? save_cursor() : restore_cursor();
			break;
		case 1049:
			if (is_on) {
				save_cursor();
				switch_screen(true);
				alternate_.assign(columns_ * rows_, erased());
			} else {
				switch_screen(false);
				restore_cursor();
			}
			break;
		default: break;
		}
	}
}

std::uint8_t Grid::colours() const
{
	std::uint8_t foreground = detail::VGA_OF_ANSI[foreground_ & 7] | ((foreground_ & 8) != 0 || is_bold_ ? 8 : 0);
	std::uint8_t background = detail::VGA_OF_ANSI[background_ & 7];
	if (is_reverse_) {
		const auto was = foreground;
		foreground = static_cast<std::uint8_t>(background | (was & 8));
		background = was & 7;
	}
	if (is_hidden_) {
		foreground = background;
	}
	return static_cast<std::uint8_t>((is_blink_ ? 0x80 : 0) | background << 4 | foreground);
}

Cell Grid::erased() const
{
	return detail::cell_of(' ', static_cast<std::uint8_t>(detail::VGA_OF_ANSI[background_ & 7] << 4 | 7));
}

void Grid::print(const unsigned char character)
{
	if (is_wrap_pending_) {
		column_ = 0;
		line_feed();
	}
	auto shown = character;
	if (is_line_drawing_ && character >= 0x5F && character <= 0x7E) {
		shown = detail::LINE_DRAWING[character - 0x5F];
	}
	if (is_insert_) {
		auto *line = &at(0, row_);
		std::copy_backward(line + column_, line + columns_ - 1, line + columns_);
	}
	at(column_, row_) = detail::cell_of(shown, colours());
	last_printed_ = character;
	if (column_ + 1 < columns_) {
		++column_;
	} else {
		is_wrap_pending_ = is_auto_wrap_;	// xterm's: the wrap waits for the next character
	}
}

void Grid::blank(const std::uint32_t row, const std::uint32_t from, const std::uint32_t to)
{
	auto *line = &at(0, row);
	std::fill(line + std::min(from, columns_), line + std::min(to, columns_), erased());
}

void Grid::line_feed()
{
	is_wrap_pending_ = false;
	if (row_ == bottom_) {
		scroll_up(top_, bottom_, 1);
	} else if (row_ + 1 < rows_) {
		++row_;
	}
}

void Grid::reverse_index()
{
	is_wrap_pending_ = false;
	if (row_ == top_) {
		scroll_down(top_, bottom_, 1);
	} else if (row_ != 0) {
		--row_;
	}
}

void Grid::scroll_up(const std::uint32_t top, const std::uint32_t bottom, const std::uint32_t count)
{
	const auto lines = std::min(count, bottom - top + 1);
	auto &cells = screen();
	if (!is_alternate_ && top == 0 && bottom == rows_ - 1) {
		for (std::uint32_t row = 0; row < lines; ++row) {
			scrolled_off_.emplace_back(cells.begin() + row * columns_, cells.begin() + (row + 1) * columns_);
		}
	}
	std::copy(cells.begin() + (top + lines) * columns_, cells.begin() + (bottom + 1) * columns_, cells.begin() + top * columns_);
	std::fill(cells.begin() + (bottom + 1 - lines) * columns_, cells.begin() + (bottom + 1) * columns_, erased());
}

void Grid::scroll_down(const std::uint32_t top, const std::uint32_t bottom, const std::uint32_t count)
{
	const auto lines = std::min(count, bottom - top + 1);
	auto &cells = screen();
	std::copy_backward(cells.begin() + top * columns_, cells.begin() + (bottom + 1 - lines) * columns_,
		cells.begin() + (bottom + 1) * columns_);
	std::fill(cells.begin() + top * columns_, cells.begin() + (top + lines) * columns_, erased());
}

void Grid::move_to(const std::uint32_t column, const std::uint32_t row)
{
	column_ = std::min(column, columns_ - 1);
	row_ = std::min(row, rows_ - 1);
	is_wrap_pending_ = false;
}

void Grid::save_cursor()
{
	auto &saved = is_alternate_ ? saved_alternate_ : saved_main_;
	saved = Saved{column_, row_, foreground_, background_, is_bold_, is_blink_, is_reverse_, is_hidden_, is_line_drawing_};
}

void Grid::restore_cursor()
{
	const auto &saved = is_alternate_ ? saved_alternate_ : saved_main_;
	move_to(saved.column, saved.row);
	foreground_ = saved.foreground;
	background_ = saved.background;
	is_bold_ = saved.is_bold;
	is_blink_ = saved.is_blink;
	is_reverse_ = saved.is_reverse;
	is_hidden_ = saved.is_hidden;
	is_line_drawing_ = saved.is_line_drawing;
}

void Grid::switch_screen(const bool to_alternate)
{
	if (is_alternate_ == to_alternate) {
		return;
	}
	is_alternate_ = to_alternate;
	is_wrap_pending_ = false;
}

void Grid::reset_tabs()
{
	tab_stops_.assign(columns_, false);
	for (std::uint32_t column = detail::TAB_WIDTH; column < columns_; column += detail::TAB_WIDTH) {
		tab_stops_[column] = true;
	}
}

void Grid::soft_reset()
{
	foreground_ = 7;
	background_ = 0;
	is_bold_ = is_blink_ = is_reverse_ = is_hidden_ = false;
	is_line_drawing_ = false;
	is_auto_wrap_ = true;
	is_insert_ = false;
	is_wrap_pending_ = false;
	top_ = 0;
	bottom_ = rows_ - 1;
	saved_main_ = saved_alternate_ = Saved{};
}

} // namespace channels::grid
