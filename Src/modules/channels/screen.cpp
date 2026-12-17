// The module channels' screen (see screen.h)
#include "screen.h"
#include "canvas.h"
#include "qos/interrupts.h"
#include "qos/io.h"
#include "qos/spinlock.h"
#include "qos/modules/uptime.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace channels::screen::detail {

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
std::uint32_t cursor;	// row * columns + column
std::uint32_t line_start;

// The cells as they should be, and as they are drawn: only those that
// differ are drawn (nothing on it is ever blanked first, which flickered,
// and the screen's memory is slow, reading it above all)
constexpr std::uint32_t MAX_COLUMNS = 320;
constexpr std::uint32_t MAX_ROWS = 100;
constexpr std::uint32_t MAX_CELLS = MAX_COLUMNS * MAX_ROWS;
constexpr std::uint16_t NOT_DRAWN = 0xFFFF;
std::uint16_t cells[MAX_CELLS];
std::uint16_t drawn[MAX_CELLS];
std::uint32_t columns = canvas::TEXT_COLUMNS;
std::uint32_t wanted_cursor;	// its cell, or past the last one: hidden
std::uint32_t drawn_cursor;
// In a picture they aren't drawn at once, but from the boot processor's
// loop (draw_waiting), so however much is written, it costs a few turns a
// tick: the cells from here on may differ, NOTHING_WAITS if none does
constexpr std::uint32_t NOTHING_WAITS = 0xFFFFFFFF;
std::uint32_t waiting_from = NOTHING_WAITS;

bool covered[TERMINALS];	// pixels are drawn instead of its text (cover)

// Whether pixels are on the screen now: text waits until they are gone
bool is_covered()
{
	return canvas::is_picture() && covered[shown];
}

// Nothing of the text is on the screen: all of it is to be drawn
void forget_drawn()
{
	for (auto &cell : drawn) {
		cell = NOT_DRAWN;
	}
	drawn_cursor = MAX_CELLS;
	waiting_from = 0;
}

std::uint16_t &cell(const std::uint32_t index)
{
	return cells[index];
}

void set_hardware_cursor(const std::uint32_t position)
{
	qos::outb(CRTC_INDEX, 0x0F);
	qos::outb(CRTC_DATA, static_cast<std::uint8_t>(position));
	qos::outb(CRTC_INDEX, 0x0E);
	qos::outb(CRTC_DATA, static_cast<std::uint8_t>(position >> 8));
}

// What changed in cells onto the screen: at once as text, in a picture soon
void show_cells(const std::uint32_t cursor_at, const std::uint32_t lines_per_screen)
{
	wanted_cursor = cursor_at;
	if (canvas::is_picture()) {
		waiting_from = 0;
		return;
	}
	for (std::uint32_t i = 0; i < lines_per_screen * columns; ++i) {
		if (drawn[i] != cells[i]) {
			drawn[i] = cells[i];
			canvas::draw(i % columns, i / columns, cells[i], false);
		}
	}
	set_hardware_cursor(cursor_at);
}

void scroll_screen(const std::uint32_t lines_per_screen)
{
	for (std::uint32_t i = 0; i < (lines_per_screen - 1) * columns; ++i) {
		cell(i) = cell(i + columns);
	}
	for (std::uint32_t i = (lines_per_screen - 1) * columns; i < lines_per_screen * columns; ++i) {
		cell(i) = BLANK;
	}
	cursor -= columns;
	line_start = line_start >= columns ? line_start - columns : 0;
}

void put_cell(const std::uint16_t value, const std::uint32_t lines_per_screen)
{
	cell(cursor++) = value;
	if (cursor >= lines_per_screen * columns) {
		scroll_screen(lines_per_screen);
	}
}

// One character onto the screen, as terminals::write keeps it in the text
void paint(const char c, const std::uint32_t lines_per_screen)
{
	switch (c) {
	case '\n':
		// a line that just filled its last row is already on the next one
		if (cursor % columns != 0 || cursor == line_start) {
			cursor += columns - cursor % columns;
			if (cursor >= lines_per_screen * columns) {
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

// The cells text at the start of a line takes
std::uint32_t width_of(const std::string_view text)
{
	std::uint32_t width = 0;
	for (const char c : text) {
		width = c == '\t' ? (width / TAB_WIDTH + 1) * TAB_WIDTH : width + 1;
	}
	return width;
}

// The rows a line takes on the screen
std::uint32_t rows_of(const std::string &line)
{
	const auto width = width_of(line);
	return width == 0 ? 1 : (width + columns - 1) / columns;
}

// Draw the terminal anew: the lines that fill the screen up to the last one
// in view (the newest, unless scrolled back); screen_lock held
void redraw(const terminals::Terminal &terminal)
{
	const auto lines_per_screen = terminal.lines_per_screen;
	for (std::uint32_t i = 0; i < lines_per_screen * columns; ++i) {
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
	const auto cursor_line = terminal.lines.size() - 1 - terminal.cursor_line_back;
	std::uint32_t terminals_cursor = 0;	// where the terminal's is: not always at the end
	for (std::size_t i = first; i < end; ++i) {
		const std::string_view line{terminal.lines[i]};
		for (const char c : line) {
			paint(c, lines_per_screen);
		}
		if (i == cursor_line) {
			const auto column = terminal.cursor_column;
			terminals_cursor = column == line.size() ? cursor
				: column < line.size() ? line_start + width_of(line.substr(0, column)) : cursor + (column - line.size());
		}
		if (i + 1 < end) {
			paint('\n', lines_per_screen);
		}
	}
	// while scrolled back, or hidden (CSI ?25 l), the cursor is off the screen
	show_cells(terminal.scrolled_back == 0 && terminal.is_cursor_shown ? terminals_cursor : lines_per_screen * columns, lines_per_screen);
}

// The boot processor's loop: what waits to be drawn, a part at a time, so
// interrupts aren't off for long
void draw_waiting(std::uintptr_t)
{
	constexpr std::uint32_t AT_ONCE = 1024;
	for (;;) {
		const qos::interrupts::Off off;
		if (!screen_lock.try_lock()) {
			return;	// maybe by a call this processor is in the middle of: the next time
		}
		if (is_covered()) {
			screen_lock.unlock();
			return;
		}
		const auto end = columns * canvas::rows();
		std::uint32_t left = AT_ONCE;
		if (waiting_from != NOTHING_WAITS && drawn_cursor != wanted_cursor) {
			if (drawn_cursor < end) {
				canvas::draw(drawn_cursor % columns, drawn_cursor / columns, drawn[drawn_cursor], false);
			}
			drawn_cursor = wanted_cursor;
			if (drawn_cursor < end) {
				drawn[drawn_cursor] = NOT_DRAWN;
				waiting_from = waiting_from < drawn_cursor ? waiting_from : drawn_cursor;
			}
		}
		while (waiting_from < end && left != 0) {
			if (drawn[waiting_from] != cells[waiting_from]) {
				drawn[waiting_from] = cells[waiting_from];
				canvas::draw(waiting_from % columns, waiting_from / columns, cells[waiting_from], waiting_from == drawn_cursor);
				--left;
			}
			++waiting_from;
		}
		const bool is_all = waiting_from >= end;
		if (is_all) {
			waiting_from = NOTHING_WAITS;
		}
		screen_lock.unlock();
		if (is_all) {
			return;
		}
	}
}

// Every terminal's rows as the screen has them; their locks are taken, so
// the screen's must not be held
void set_lines(const std::uint32_t lines)
{
	for (std::uint32_t index = 0; index < TERMINALS; ++index) {
		auto &terminal = *terminals::get(index);
		const qos::SpinLock::Hold hold{terminal.lock};
		terminal.lines_per_screen = lines;
	}
}

// The canvas is another one: all of the terminal shown drawn on it
void start_anew()
{
	set_lines(canvas::rows());
	std::uint32_t index;
	{
		const qos::SpinLock::Hold hold{screen_lock};
		index = shown;
	}
	auto &terminal = *terminals::get(index);
	const qos::SpinLock::Hold hold{terminal.lock};
	const qos::SpinLock::Hold screen{screen_lock};
	redraw(terminal);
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
	detail::show_cells(terminal.is_cursor_shown ? detail::cursor : terminal.lines_per_screen * detail::columns, terminal.lines_per_screen);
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
	const bool was_covered = detail::is_covered();
	detail::shown = index;
	if (was_covered && !detail::is_covered()) {
		canvas::clear();
		detail::forget_drawn();
	}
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
	for (std::uint32_t i = 0; i < terminals::SCREEN_LINES * detail::columns; ++i) {
		detail::cells[i] = reinterpret_cast<const volatile std::uint16_t *>(0xB8000)[i];
		detail::drawn[i] = detail::cells[i];
	}
	const auto cursor_row = screen_cursor / detail::columns < terminals::SCREEN_LINES
		? screen_cursor / detail::columns : terminals::SCREEN_LINES - 1;
	for (std::uint32_t row = 0; row <= cursor_row; ++row) {
		std::string line;
		const auto end = row == cursor_row ? screen_cursor % detail::columns : detail::columns;
		for (std::uint32_t column = 0; column < end; ++column) {
			line.push_back(static_cast<char>(detail::cell(row * detail::columns + column) & 0xFF));
		}
		while (row != cursor_row && !line.empty() && line.back() == ' ') {
			line.pop_back();
		}
		terminal.lines.push_back(std::move(line));
	}
	detail::cursor = cursor_row * detail::columns + screen_cursor % detail::columns;
	detail::line_start = cursor_row * detail::columns;
	detail::shown = 0;
	detail::has_screen = true;
}

void cover(const std::uint32_t index, const bool is_covered)
{
	if (index >= TERMINALS) {
		return;
	}
	const qos::SpinLock::Hold hold{detail::screen_lock};
	const bool was_covered = detail::is_covered();
	detail::covered[index] = is_covered;
	if (was_covered && !detail::is_covered()) {
		canvas::clear();
		detail::forget_drawn();	// its cells were kept up to date
	}
}

bool draw_rows(const std::uint32_t index, const std::uint32_t row, const std::uint32_t rows, const std::uint8_t *const pixels,
	const std::uint32_t pitch)
{
	const qos::SpinLock::Hold hold{detail::screen_lock};
	if (index != detail::shown || !detail::is_covered()) {
		return false;
	}
	canvas::draw_rows(row, rows, pixels, pitch);
	return true;
}

bool has_hidden()
{
	const qos::SpinLock::Hold hold{detail::screen_lock};
	return canvas::has_hidden();
}

bool draw_hidden(const std::uint32_t index, const std::uint32_t row, const std::uint32_t rows,
	const std::uint8_t *const pixels, const std::uint32_t pitch)
{
	const qos::SpinLock::Hold hold{detail::screen_lock};
	if (index != detail::shown || !detail::is_covered() || !canvas::has_hidden()) {
		return false;
	}
	canvas::draw_hidden(row, rows, pixels, pitch);
	return true;
}

bool flip(const std::uint32_t index)
{
	const qos::SpinLock::Hold hold{detail::screen_lock};
	if (index != detail::shown || !detail::is_covered() || !canvas::has_hidden()) {
		return false;
	}
	canvas::flip();
	return true;
}

bool is_flipping()
{
	const qos::SpinLock::Hold hold{detail::screen_lock};
	return canvas::is_flipping();
}

bool picture_size(PictureSize &size)
{
	const qos::SpinLock::Hold hold{detail::screen_lock};
	if (!canvas::is_picture()) {
		return false;
	}
	size = canvas::picture_size();
	return true;
}

Size size()
{
	const qos::SpinLock::Hold hold{detail::screen_lock};
	return {canvas::columns(), canvas::rows()};
}

bool init()
{
	return uptime::in_background(reinterpret_cast<std::uintptr_t>(&detail::draw_waiting), 0);
}

bool use_picture(const Picture &picture)
{
	{
		const qos::SpinLock::Hold hold{detail::screen_lock};
		if (!detail::has_screen || canvas::is_picture() || !canvas::use_picture(picture)) {
			return false;
		}
		if (canvas::columns() > detail::MAX_COLUMNS || canvas::rows() > detail::MAX_ROWS) {
			canvas::use_text();
			return false;
		}
		canvas::clear();
		detail::columns = canvas::columns();
		for (auto &cell : detail::drawn) {
			cell = detail::NOT_DRAWN;
		}
		detail::drawn_cursor = detail::MAX_CELLS;
	}
	detail::start_anew();
	return true;
}

void use_text()
{
	{
		const qos::SpinLock::Hold hold{detail::screen_lock};
		if (!canvas::is_picture()) {
			return;
		}
		canvas::use_text();
		detail::columns = canvas::columns();
		detail::waiting_from = detail::NOTHING_WAITS;
		for (auto &cell : detail::drawn) {
			cell = detail::NOT_DRAWN;
		}
	}
	detail::start_anew();
}

} // namespace channels::screen
