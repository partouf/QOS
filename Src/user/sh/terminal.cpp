#include "terminal.h"

#include "qos/modules/channels.h"
#include "qos/runtime/stream.h"

#include <cstddef>
#include <span>
#include <string>
#include <string_view>

namespace sh::terminal::detail {

constexpr char ESCAPE = 0x1B;
constexpr char DELETE = 0x7F;		// Backspace in raw mode
constexpr char CONTROL_C = 0x03;
constexpr char CONTROL_D = 0x04;

// The next byte of the standard input; false at the end
bool read_byte(char &byte)
{
	return qos::runtime::stream::in().read(std::span<char>{&byte, 1}) == 1;
}

// A character taken back: on QOS's own terminals '\b' alone would do, an xterm
// (over ssh) only moves back with it
constexpr std::string_view TAKE_BACK = "\b \b";

// Take back what the line shows
void erase(const std::string &line)
{
	std::string text;
	for (std::size_t i = 0; i < line.size(); ++i) {
		text += TAKE_BACK;
	}
	show(text);
}

// The next line typed on the terminal (in raw mode), edited here; false at
// the end (Ctrl+D on an empty line, or no more input)
bool edit_line(std::string &line, const History &history)
{
	using namespace std::literals;
	line.clear();
	std::string draft;	// what was typed before going up into the history
	std::size_t shown = history.size();	// history.size(): the line being typed
	char byte;
	while (read_byte(byte)) {
		if (byte == '\n' || byte == '\r') {
			show("\n"sv);
			return true;
		}
		if (byte == DELETE || byte == '\b') {
			if (!line.empty()) {
				line.pop_back();
				show(TAKE_BACK);
			}
		} else if (byte == CONTROL_C) {
			show("^C\n"sv);
			line.clear();
			return true;
		} else if (byte == CONTROL_D) {
			if (line.empty()) {
				show("\n"sv);
				return false;
			}
		} else if (byte == ESCAPE) {
			char introducer;
			char key;
			if (!read_byte(introducer) || !read_byte(key) || (introducer != '[' && introducer != 'O')) {
				continue;	// other sequences are ignored
			}
			std::size_t wanted = shown;
			if (key == 'A' && shown > 0) {
				wanted = shown - 1;
			} else if (key == 'B' && shown < history.size()) {
				wanted = shown + 1;
			}
			if (wanted == shown) {
				continue;
			}
			if (shown == history.size()) {
				draft = line;
			}
			erase(line);
			shown = wanted;
			line = shown == history.size() ? draft : history[shown];
			show(line);
		} else if (static_cast<unsigned char>(byte) >= ' ') {
			line.push_back(byte);
			show(std::string_view{&byte, 1});
		}
	}
	return false;
}

// The next line of the standard input without its '\n'; false at the end
bool read_line(std::string &line)
{
	line.clear();
	char byte;
	while (read_byte(byte)) {
		if (byte == '\n') {
			return true;
		}
		line.push_back(byte);
	}
	return !line.empty();
}

} // namespace sh::terminal::detail

namespace sh::terminal {

void show(const std::string_view text)
{
	qos::runtime::stream::out().write(text);
	qos::runtime::stream::out().flush();
}

Input::Input() : modes_{channels::mode(channels::IN)}
{
}

bool Input::is_terminal() const
{
	return modes_ != channels::NO_MODES;
}

bool Input::next_line(std::string &line, const History &history)
{
	if (!is_terminal()) {
		return detail::read_line(line);
	}
	static_cast<void>(channels::set_mode(channels::IN, channels::MODE_CR_TO_NL | (modes_ & channels::MODE_NL_TO_CRNL)));
	const bool more = detail::edit_line(line, history);
	static_cast<void>(channels::set_mode(channels::IN, modes_));
	return more;
}

} // namespace sh::terminal
