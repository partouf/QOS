// The module channels' screen (see screen.h)
#include "screen.h"
#include "qos/io.h"
#include "qos/spinlock.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace channels::screen::detail {

constexpr std::uint32_t COLUMNS = 80;	// VGA text mode
constexpr std::uintptr_t VGA_TEXT = 0xB8000;
constexpr std::uint16_t ATTRIBUTE = 0x0700;	// light grey on black
constexpr std::uint16_t BLANK = ATTRIBUTE | ' ';
constexpr std::uint32_t TAB_WIDTH = 8;
constexpr std::uint16_t CRTC_INDEX = 0x3D4;
constexpr std::uint16_t CRTC_DATA = 0x3D5;

// Which terminal it shows, where that one's next character goes and where
// its unfinished line starts (for '\r'); all under screen_lock
qos::SpinLock screen_lock;	// taken after a terminal's lock
bool has_screen;	// take() was called
std::uint32_t shown;
std::uint32_t cursor;	// row * COLUMNS + column
std::uint32_t line_start;

// A page is composed here when the terminal is drawn anew, then only the
// cells that differ go to the screen: nothing on it is ever blanked first
// (that flickered: every redraw showed an empty screen for a moment), and
// a cell that stays the same isn't written (VGA memory is slow, uncached)
constexpr std::uint32_t MAX_CELLS = terminals::SCREEN_LINES * COLUMNS;
std::uint16_t composed[MAX_CELLS];
bool is_composing;	// redraw: cell() is composed's, not the screen's

volatile std::uint16_t &cell(const std::uint32_t index)
{
	return is_composing ? composed[index] : reinterpret_cast<volatile std::uint16_t *>(VGA_TEXT)[index];
}

void set_hardware_cursor(const std::uint32_t position)
{
	qos::outb(CRTC_INDEX, 0x0F);
	qos::outb(CRTC_DATA, static_cast<std::uint8_t>(position));
	qos::outb(CRTC_INDEX, 0x0E);
	qos::outb(CRTC_DATA, static_cast<std::uint8_t>(position >> 8));
}

void scroll_screen(const std::uint32_t lines_per_screen)
{
	for (std::uint32_t i = 0; i < (lines_per_screen - 1) * COLUMNS; ++i) {
		cell(i) = cell(i + COLUMNS);
	}
	for (std::uint32_t i = (lines_per_screen - 1) * COLUMNS; i < lines_per_screen * COLUMNS; ++i) {
		cell(i) = BLANK;
	}
	cursor -= COLUMNS;
	line_start = line_start >= COLUMNS ? line_start - COLUMNS : 0;
}

void put_cell(const std::uint16_t value, const std::uint32_t lines_per_screen)
{
	cell(cursor++) = value;
	if (cursor >= lines_per_screen * COLUMNS) {
		scroll_screen(lines_per_screen);
	}
}

// One character onto the screen, as terminals::write keeps it in the text
void paint(const char c, const std::uint32_t lines_per_screen)
{
	switch (c) {
	case '\n':
		// a line that just filled its last row is already on the next one
		if (cursor % COLUMNS != 0 || cursor == line_start) {
			cursor += COLUMNS - cursor % COLUMNS;
			if (cursor >= lines_per_screen * COLUMNS) {
				scroll_screen(lines_per_screen);
			}
		}
		line_start = cursor;
		break;
	case '\r':
		while (cursor > line_start) {
			cell(--cursor) = BLANK;
		}
		break;
	case '\b':
		if (cursor > line_start) {
			cell(--cursor) = BLANK;
		}
		break;
	case '\t':
		do {
			put_cell(BLANK, lines_per_screen);
		} while ((cursor - line_start) % TAB_WIDTH != 0);
		break;
	default:
		put_cell(static_cast<std::uint16_t>(ATTRIBUTE | static_cast<unsigned char>(c)), lines_per_screen);
		break;
	}
}

// The rows a line takes on the screen
std::uint32_t rows_of(const std::string &line)
{
	std::uint32_t width = 0;
	for (const char c : line) {
		width = c == '\t' ? (width / TAB_WIDTH + 1) * TAB_WIDTH : width + 1;
	}
	return width == 0 ? 1 : (width + COLUMNS - 1) / COLUMNS;
}

// Draw the terminal anew: the lines that fill the screen up to the last one
// in view (the newest, unless scrolled back); screen_lock held
void redraw(const terminals::Terminal &terminal)
{
	const auto lines_per_screen = terminal.lines_per_screen < terminals::SCREEN_LINES ? terminal.lines_per_screen
		: terminals::SCREEN_LINES;
	is_composing = true;
	for (std::uint32_t i = 0; i < lines_per_screen * COLUMNS; ++i) {
		cell(i) = BLANK;
	}
	cursor = 0;
	line_start = 0;
	const std::size_t end = terminal.lines.size() - terminal.scrolled_back;
	std::size_t first = end;
	std::uint32_t rows = 0;
	while (first > 0 && rows + rows_of(terminal.lines[first - 1]) <= lines_per_screen) {
		rows += rows_of(terminal.lines[--first]);
	}
	if (first == end && end > 0) {
		first = end - 1;	// one line longer than the screen: its end
	}
	for (std::size_t i = first; i < end; ++i) {
		for (const char c : terminal.lines[i]) {
			paint(c, lines_per_screen);
		}
		if (i + 1 < end) {
			paint('\n', lines_per_screen);
		}
	}
	is_composing = false;
	for (std::uint32_t i = 0; i < lines_per_screen * COLUMNS; ++i) {
		if (cell(i) != composed[i]) {
			cell(i) = composed[i];
		}
	}
	// while scrolled back, or hidden (CSI ?25 l), the cursor is off the screen
	set_hardware_cursor(terminal.scrolled_back == 0 && terminal.is_cursor_shown ? cursor : lines_per_screen * COLUMNS);
}

} // namespace channels::screen::detail

namespace channels::screen {

void show_written(const std::uint32_t index, const terminals::Terminal &terminal, const std::string_view text,
	const bool is_appended)
{
	const qos::SpinLock::Hold screen{detail::screen_lock};
	if (!detail::has_screen || detail::shown != index || terminal.scrolled_back != 0) {
		return;
	}
	if (!is_appended) {
		detail::redraw(terminal);	// the cursor moved or text was replaced: drawn from its lines
		return;
	}
	for (const char c : text) {
		detail::paint(c, terminal.lines_per_screen);
	}
	detail::set_hardware_cursor(terminal.is_cursor_shown ? detail::cursor : terminal.lines_per_screen * detail::COLUMNS);
}

bool show(const std::uint32_t index)
{
	auto *terminal = terminals::get(index);
	if (terminal == nullptr) {
		return false;
	}
	const qos::SpinLock::Hold hold{terminal->lock};
	const qos::SpinLock::Hold screen{detail::screen_lock};
	if (!detail::has_screen) {
		return false;
	}
	detail::shown = index;
	detail::redraw(*terminal);
	return true;
}

std::uint32_t shown()
{
	const qos::SpinLock::Hold screen{detail::screen_lock};
	return detail::shown;
}

void scroll(const std::int32_t lines)
{
	std::uint32_t index;
	{
		const qos::SpinLock::Hold screen{detail::screen_lock};
		if (!detail::has_screen) {
			return;
		}
		index = detail::shown;
	}
	auto &terminal = *terminals::get(index);
	const qos::SpinLock::Hold hold{terminal.lock};
	const auto most = terminal.lines.size() - 1;	// the oldest line at the bottom
	const std::int64_t back = static_cast<std::int64_t>(terminal.scrolled_back) + lines;
	terminal.scrolled_back = back < 0 ? 0 : (static_cast<std::size_t>(back) > most ? most : static_cast<std::size_t>(back));
	const qos::SpinLock::Hold screen{detail::screen_lock};
	if (detail::shown == index) {
		detail::redraw(terminal);
	}
}

void take(const std::uint32_t screen_cursor)
{
	auto &terminal = *terminals::get(0);
	const qos::SpinLock::Hold hold{terminal.lock};
	const qos::SpinLock::Hold screen{detail::screen_lock};
	if (detail::has_screen) {
		return;
	}
	// every row up to the cursor's a line (trailing blanks dropped); the
	// cursor's row, up to it, the unfinished one
	terminal.lines.clear();
	const auto cursor_row = screen_cursor / detail::COLUMNS < terminals::SCREEN_LINES
		? screen_cursor / detail::COLUMNS : terminals::SCREEN_LINES - 1;
	for (std::uint32_t row = 0; row <= cursor_row; ++row) {
		std::string line;
		const auto end = row == cursor_row ? screen_cursor % detail::COLUMNS : detail::COLUMNS;
		for (std::uint32_t column = 0; column < end; ++column) {
			line.push_back(static_cast<char>(detail::cell(row * detail::COLUMNS + column) & 0xFF));
		}
		while (row != cursor_row && !line.empty() && line.back() == ' ') {
			line.pop_back();
		}
		terminal.lines.push_back(std::move(line));
	}
	detail::cursor = cursor_row * detail::COLUMNS + screen_cursor % detail::COLUMNS;
	detail::line_start = cursor_row * detail::COLUMNS;
	detail::shown = 0;
	detail::has_screen = true;
}

} // namespace channels::screen
