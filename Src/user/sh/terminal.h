// The shell's input and output: lines from a terminal, edited here, or
// plain lines from a file
#pragma once

#include "history.h"

#include <cstdint>
#include <string>
#include <string_view>

namespace sh::terminal {

// text on the standard output, at once
void show(std::string_view text);

// Where commands come from. From a terminal the line is edited here, the
// terminal in raw mode while it is read and in its own modes otherwise
// (while a program runs): typed characters echoed, Backspace, Up and Down
// through history (the line being typed comes back below the newest),
// Ctrl+C drops the line, Ctrl+D on an empty line ends the input. From a
// file: plain lines.
class Input {
public:
	Input();
	// The next line, without its '\n'; false at the end of the input
	bool next_line(std::string &line, const History &history);
	bool is_terminal() const;

private:
	std::uint32_t modes_;	// the terminal's own, channels::NO_MODES if not one
};

} // namespace sh::terminal
