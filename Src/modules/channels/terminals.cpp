// The module channels' terminals as text (see terminals.h)
#include "terminals.h"
#include "screen.h"
#include "qos/memory.h"
#include "qos/modules/debug.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace channels::terminals::detail {

Terminal *terminals[TERMINALS];	// made by init()

namespace sequences = channels::escape_sequences;

// The line the cursor is in (the lock held)
std::string &cursor_line(Terminal &terminal)
{
	return terminal.lines[terminal.lines.size() - 1 - terminal.cursor_line_back];
}

// Whether the cursor is at the end of the newest line, where writing appends
bool is_at_end(const Terminal &terminal)
{
	return terminal.cursor_line_back == 0 && terminal.cursor_column == terminal.lines.back().size();
}

// The lines on the screen: the newest lines_per_screen (or all there are)
std::size_t lines_on_screen(const Terminal &terminal)
{
	return terminal.lines.size() < terminal.lines_per_screen ? terminal.lines.size() : terminal.lines_per_screen;
}

void start_new_line(Terminal &terminal)
{
	terminal.lines.emplace_back();
	if (terminal.lines.size() > MAX_LINES) {
		terminal.lines.pop_front();
	}
	if (terminal.scrolled_back != 0 && terminal.scrolled_back + 1 < terminal.lines.size()) {
		++terminal.scrolled_back;	// the view stays where it is
	}
	terminal.cursor_column = 0;
}

// c at the cursor: replacing what is there, spaces in between past the
// line's end
void put(Terminal &terminal, const char c)
{
	auto &line = cursor_line(terminal);
	if (terminal.cursor_column < line.size()) {
		line[terminal.cursor_column] = c;
	} else {
		line.append(terminal.cursor_column - line.size(), ' ');
		line.push_back(c);
	}
	++terminal.cursor_column;
}

// A control character or a character to show
void add_character(Terminal &terminal, const char c)
{
	switch (c) {
	case '\n':
		if (terminal.cursor_line_back != 0) {
			--terminal.cursor_line_back;
			terminal.cursor_column = 0;
		} else {
			start_new_line(terminal);
		}
		break;
	case '\r':
		terminal.cursor_column = 0;
		break;
	case '\b':
		if (is_at_end(terminal) && !terminal.lines.back().empty()) {
			terminal.lines.back().pop_back();	// input's echo of Backspace
			--terminal.cursor_column;
		} else if (terminal.cursor_column != 0) {
			--terminal.cursor_column;
		}
		break;
	case '\f':
		terminal.lines.clear();
		terminal.lines.emplace_back();
		terminal.scrolled_back = 0;
		terminal.cursor_line_back = 0;
		terminal.cursor_column = 0;
		break;
	default:
		put(terminal, c);
		break;
	}
}

// Erase in the display (CSI n J): 0 from the cursor to the end of the
// screen, 1 from its start to the cursor, 2 all of it
void erase_in_display(Terminal &terminal, const std::uint32_t mode)
{
	const auto last = terminal.lines.size() - 1;
	const auto cursor = last - terminal.cursor_line_back;
	const auto first_on_screen = terminal.lines.size() - lines_on_screen(terminal);
	for (std::size_t i = first_on_screen; i <= last; ++i) {
		auto &line = terminal.lines[i];
		if (mode == 2 || (mode == 0 && i > cursor) || (mode == 1 && i < cursor)) {
			line.clear();
		} else if (i == cursor && mode == 0 && terminal.cursor_column < line.size()) {
			line.resize(terminal.cursor_column);
		} else if (i == cursor && mode == 1) {
			line.replace(0, terminal.cursor_column + 1 < line.size() ? terminal.cursor_column + 1 : line.size(),
				terminal.cursor_column + 1 < line.size() ? terminal.cursor_column + 1 : line.size(), ' ');
		}
	}
}

// Erase in the cursor's line (CSI n K): 0 from the cursor to its end, 1
// from its start to the cursor, 2 all of it
void erase_in_line(Terminal &terminal, const std::uint32_t mode)
{
	auto &line = cursor_line(terminal);
	if (mode == 2) {
		line.clear();
	} else if (mode == 1) {
		const auto end = terminal.cursor_column + 1 < line.size() ? terminal.cursor_column + 1 : line.size();
		line.replace(0, end, end, ' ');
	} else if (terminal.cursor_column < line.size()) {
		line.resize(terminal.cursor_column);
	}
}

// Move the cursor to row and column (from 1) of the screen
void move_to(Terminal &terminal, const std::uint32_t row, const std::uint32_t column)
{
	const auto first_on_screen = terminal.lines.size() - lines_on_screen(terminal);
	const auto wanted_row = row - 1 < terminal.lines_per_screen ? row - 1 : terminal.lines_per_screen - 1;
	const std::size_t line = first_on_screen + wanted_row;
	while (terminal.lines.size() <= line) {
		terminal.lines.emplace_back();
	}
	terminal.cursor_line_back = terminal.lines.size() - 1 - line;
	terminal.cursor_column = column - 1;
}

// Add text to a terminal (its lock held): whether it only appended at the
// end of the newest line (the screen can then draw just the new text)
bool add(Terminal &terminal, const std::string_view text)
{
	bool is_appended = true;
	for (const char c : text) {
		const auto action = terminal.parser.feed(c);
		switch (action.kind) {
		case sequences::Kind::PENDING:
		case sequences::Kind::IGNORED:
			is_appended = false;	// the screen would show the sequence's bytes
			break;
		case sequences::Kind::TEXT:
			is_appended = is_appended && (c == '\n' ? terminal.cursor_line_back == 0
				: c != '\r' && c != '\f' && is_at_end(terminal));
			add_character(terminal, c);
			break;
		case sequences::Kind::CURSOR_UP: {
			const auto most = lines_on_screen(terminal) - 1;
			const auto wanted = terminal.cursor_line_back + action.first;
			terminal.cursor_line_back = wanted < most ? wanted : most;
			is_appended = false;
			break;
		}
		case sequences::Kind::CURSOR_DOWN:
			terminal.cursor_line_back = terminal.cursor_line_back > action.first ? terminal.cursor_line_back - action.first : 0;
			is_appended = false;
			break;
		case sequences::Kind::CURSOR_FORWARD:
			terminal.cursor_column += action.first;
			is_appended = false;
			break;
		case sequences::Kind::CURSOR_BACK:
			terminal.cursor_column = terminal.cursor_column > action.first ? terminal.cursor_column - action.first : 0;
			is_appended = false;
			break;
		case sequences::Kind::CURSOR_POSITION:
			move_to(terminal, action.first, action.second);
			is_appended = false;
			break;
		case sequences::Kind::ERASE_IN_LINE:
			erase_in_line(terminal, action.first);
			is_appended = false;
			break;
		case sequences::Kind::ERASE_IN_DISPLAY:
			erase_in_display(terminal, action.first);
			is_appended = false;
			break;
		case sequences::Kind::CURSOR_HIDE:
		case sequences::Kind::CURSOR_SHOW:
			terminal.is_cursor_shown = action.kind == sequences::Kind::CURSOR_SHOW;
			is_appended = false;	// the screen places the hardware cursor anew
			break;
		}
	}
	return is_appended;
}

} // namespace channels::terminals::detail

namespace channels::terminals {

bool init()
{
	for (auto &terminal : detail::terminals) {
		terminal = new Terminal;
	}
	return true;
}

Terminal *get(const std::uint32_t index)
{
	return index < TERMINALS ? detail::terminals[index] : nullptr;
}

void write(const std::uint32_t index, const std::string_view text)
{
	auto *terminal = get(index);
	if (terminal == nullptr) {
		return;
	}
	const qos::SpinLock::Hold hold{terminal->lock};
	const bool is_appended = detail::add(*terminal, text);
	if (terminal->is_watched) {
		terminal->watched_output += text;
		if (terminal->watched_output.size() > MAX_WATCHED) {
			terminal->watched_output.erase(0, terminal->watched_output.size() - MAX_WATCHED);
		}
	}
	screen::show_written(index, *terminal, text, is_appended);
}

void output(const std::uint32_t index, const std::string_view text)
{
	if (index == 0) {
		debug::print(text);
	} else {
		write(index, text);
	}
}

bool watch(const std::uint32_t index)
{
	auto *terminal = get(index);
	if (terminal == nullptr) {
		return false;
	}
	const qos::SpinLock::Hold hold{terminal->lock};
	terminal->is_watched = true;
	return true;
}

std::uint32_t take_output(const std::uint32_t index, const std::span<char> out)
{
	auto *terminal = get(index);
	if (terminal == nullptr) {
		return 0;
	}
	const qos::SpinLock::Hold hold{terminal->lock};
	const auto count = terminal->watched_output.size() < out.size() ? terminal->watched_output.size() : out.size();
	memcpy(out.data(), terminal->watched_output.data(), count);
	terminal->watched_output.erase(0, count);
	return count;
}

} // namespace channels::terminals
