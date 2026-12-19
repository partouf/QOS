// channels' terminal emulator (Src/modules/channels/grid.cpp): what vim
// and other full-screen programs do with an xterm (TERM=xterm), checked on
// the cells.
#include "../../Src/modules/channels/grid.h"

#include <cstdio>
#include <string>
#include <string_view>

namespace grid_test::detail {

using channels::grid::Cell;
using channels::grid::Grid;

int checks = 0;
int failures = 0;

void check(const char *name, const bool passed)
{
	++checks;
	if (!passed) {
		++failures;
		std::printf("FAIL %s\n", name);
	}
}

// Row's characters, trailing blanks dropped
std::string text_of(const Grid &grid, const std::uint32_t row)
{
	std::string text;
	for (std::uint32_t column = 0; column < grid.columns(); ++column) {
		text += static_cast<char>(grid.cell(column, row) & 0xFF);
	}
	return text.substr(0, text.find_last_not_of(' ') + 1);
}

std::uint8_t colours_at(const Grid &grid, const std::uint32_t column, const std::uint32_t row)
{
	return static_cast<std::uint8_t>(grid.cell(column, row) >> 8);
}

bool cursor_at(const Grid &grid, const std::uint32_t column, const std::uint32_t row)
{
	return grid.cursor_column() == column && grid.cursor_row() == row;
}

void test_text()
{
	Grid grid{10, 4};
	grid.write("hello\nworld");
	check("text and a newline (ONLCR)", text_of(grid, 0) == "hello" && text_of(grid, 1) == "world" && cursor_at(grid, 5, 1));
	grid.set_newline_returns(false);
	grid.write("\nx");
	check("without ONLCR a newline keeps the column", text_of(grid, 2) == "     x");
	grid.write("\r\b\bab");
	check("CR, backspace at column 0", text_of(grid, 2) == "ab   x" && cursor_at(grid, 2, 2));
	grid.write("\tT");
	check("a tab to column 8", text_of(grid, 2) == "ab   x  T");
}

void test_wrap()
{
	Grid grid{5, 3};
	grid.write("abcde");
	check("the last column: the wrap waits (xenl)", cursor_at(grid, 4, 0) && text_of(grid, 1).empty());
	grid.write("f");
	check("the next character wraps", text_of(grid, 0) == "abcde" && text_of(grid, 1) == "f");
	grid.write("\x1b[1;5Hg");
	check("cup cancels nothing: g at the last column", text_of(grid, 0) == "abcdg");
	grid.write("\r\x1b[?7l\x1b[1;1H12345678");
	check("auto-wrap off: the last column takes the rest", text_of(grid, 0) == "12348" && text_of(grid, 1) == "f");
}

void test_cursor_and_erase()
{
	Grid grid{10, 3};
	grid.write("0123456789\x1b[2;3Habc\x1b[1;4H\x1b[K");
	check("cup and el", text_of(grid, 0) == "012" && text_of(grid, 1) == "  abc");
	grid.write("\x1b[2;4H\x1b[1K");
	check("el 1: to the cursor", text_of(grid, 1) == "    c");
	grid.write("\x1b[A\x1b[3C");
	check("cursor up and forward", cursor_at(grid, 6, 0));
	grid.write("\x1b[3d\x1b[5Gx");
	check("vpa and hpa", text_of(grid, 2) == "    x");
	grid.write("\x1b[2J");
	check("ed 2: all blank", text_of(grid, 0).empty() && text_of(grid, 1).empty() && text_of(grid, 2).empty());
	grid.write("\x1b[Habcdef\x1b[1;2H\x1b[2X");
	check("ech", text_of(grid, 0) == "a  def");
}

void test_insert_delete()
{
	Grid grid{8, 3};
	grid.write("abcdef\x1b[1;2H\x1b[2P");
	check("dch: the rest moves left", text_of(grid, 0) == "adef");
	grid.write("\x1b[3@");
	check("ich: blanks in, the rest moves right", text_of(grid, 0) == "a   def");
	grid.write("\x1b[4hXY\x1b[4l");
	check("insert mode", text_of(grid, 0) == "aXY   de");
	Grid lines{4, 4};
	lines.write("1\n2\n3\n4\x1b[2;1H\x1b[L");
	check("il: a line in, the last out", text_of(lines, 0) == "1" && text_of(lines, 1).empty() && text_of(lines, 2) == "2"
		&& text_of(lines, 3) == "3");
	lines.write("\x1b[M\x1b[M");
	check("dl: lines out, blanks at the bottom", text_of(lines, 1) == "3" && text_of(lines, 2).empty());
}

void test_scroll_region()
{
	Grid grid{4, 5};
	grid.write("a\nb\nc\nd\ne\x1b[2;4r");
	check("csr: the cursor home", cursor_at(grid, 0, 0));
	grid.write("\x1b[4;1H\nX");
	check("a line feed at the region's bottom scrolls only the region", text_of(grid, 0) == "a" && text_of(grid, 1) == "c"
		&& text_of(grid, 2) == "d" && text_of(grid, 3) == "X" && text_of(grid, 4) == "e");
	check("the region's scroll keeps no scrollback", grid.take_scrolled_off().empty());
	grid.write("\x1b[2;1H\x1bMY");
	check("reverse index at the region's top scrolls down", text_of(grid, 1) == "Y" && text_of(grid, 2) == "c"
		&& text_of(grid, 4) == "e");
	grid.write("\x1b[r\x1b[5;1H\n");
	const auto off = grid.take_scrolled_off();
	check("the whole screen scrolling: its top row to the scrollback", off.size() == 1 && (off[0][0] & 0xFF) == 'a');
}

void test_attributes()
{
	Grid grid{6, 2};
	grid.write("\x1b[1;31mR\x1b[0;44mB\x1b[7mV\x1b[m");
	check("bold red: bright red on black", colours_at(grid, 0, 0) == 0x0C);
	check("blue background", colours_at(grid, 1, 0) == 0x17);
	check("reverse: the colours swapped", colours_at(grid, 2, 0) == 0x71);
	grid.write("\x1b[42m\x1b[K");
	check("background colour erase (bce)", colours_at(grid, 5, 0) == 0x27);
	grid.write("\x1b[m\r\n\x1b(0lqk\x1b(Bq");
	check("line drawing", (grid.cell(0, 1) & 0xFF) == 0xDA && (grid.cell(1, 1) & 0xFF) == 0xC4 && (grid.cell(2, 1) & 0xFF) == 0xBF
		&& (grid.cell(3, 1) & 0xFF) == 'q');
	grid.write("\x1b[38;5;196mZ");
	check("256 colours skipped whole", (grid.cell(4, 1) & 0xFF) == 'Z');
}

void test_alternate_screen()
{
	Grid grid{6, 3};
	grid.write("shell\r\n$ ");
	grid.write("\x1b[?1049h\x1b[H\x1b[2Jvim");
	check("the alternate screen: its own, blank", text_of(grid, 0) == "vim" && text_of(grid, 1).empty() && grid.is_alternate());
	grid.write("\x1b[?1049l");
	check("back: the shell's screen and its cursor", text_of(grid, 0) == "shell" && text_of(grid, 1) == "$"
		&& cursor_at(grid, 2, 1) && !grid.is_alternate());
}

void test_modes_and_replies()
{
	Grid grid{8, 4};
	grid.write("\x1b[?1h\x1b=\x1b[?25l");
	check("application cursor keys, the cursor hidden", grid.is_application_cursor() && !grid.is_cursor_shown());
	grid.write("\x1b[?1l\x1b>\x1b[?12;25h");
	check("and back", !grid.is_application_cursor() && grid.is_cursor_shown());
	grid.write("\x1b[3;5H\x1b[6n");
	check("the cursor position report", grid.take_replies() == "\x1b[3;5R");
	grid.write("\x1b]2;a title\x07" "ab\x1b]0;other\x1b\\c");
	check("OSC strings dropped (BEL and ST)", text_of(grid, 2) == "    abc");
	grid.write("\x1b[");
	grid.write("1;");
	grid.write("2H!");
	check("a sequence split across writes", text_of(grid, 0) == " !");
	grid.write("\x1b[!p\x1b[1m");
	grid.write("\x1b" "7\x1b[4;8HZ\x1b" "8Q");
	check("save and restore the cursor", text_of(grid, 0) == " !Q" && (grid.cell(7, 3) & 0xFF) == 'Z');
}

void test_resize()
{
	Grid grid{4, 4};
	grid.write("1\n2\n3\n4");
	grid.resize(6, 2);
	check("smaller: the cursor's rows kept, those above to the scrollback", text_of(grid, 0) == "3" && text_of(grid, 1) == "4"
		&& cursor_at(grid, 1, 1) && grid.take_scrolled_off().size() == 2);
	grid.write("xyzw");
	check("and its new width", text_of(grid, 1) == "4xyzw");
}

} // namespace grid_test::detail

int main()
{
	namespace detail = grid_test::detail;
	detail::test_text();
	detail::test_wrap();
	detail::test_cursor_and_erase();
	detail::test_insert_delete();
	detail::test_scroll_region();
	detail::test_attributes();
	detail::test_alternate_screen();
	detail::test_modes_and_replies();
	detail::test_resize();
	std::printf("grid: %d checks, %d failed\n", detail::checks, detail::failures);
	return detail::failures == 0 ? 0 : 1;
}
