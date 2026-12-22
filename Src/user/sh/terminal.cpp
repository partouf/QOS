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
constexpr char CONTROL_A = 0x01;
constexpr char CONTROL_C = 0x03;
constexpr char CONTROL_D = 0x04;
constexpr char CONTROL_E = 0x05;

// The next byte of the standard input; false at the end
bool read_byte(char &byte)
{
	return qos::runtime::stream::in().read(std::span<char>{&byte, 1}) == 1;
}

// Cursor movement and erasing, as QOS's terminals (the module channels) and
// an xterm (over ssh) both take them
std::string left(const std::size_t columns)
{
	return columns == 0 ? std::string{} : "\x1B[" + std::to_string(columns) + "D";
}

std::string right(const std::size_t columns)
{
	return columns == 0 ? std::string{} : "\x1B[" + std::to_string(columns) + "C";
}

constexpr std::string_view ERASE_TO_END = "\x1B[K";

// The line being edited, and the cursor in it (0: before the first
// character, size(): after the last), as the terminal shows them
class Editor {
public:
	const std::string &line() const { return line_; }

	void insert(const char c)
	{
		line_.insert(cursor_, 1, c);
		++cursor_;
		redraw_from(cursor_ - 1);
	}

	// Backspace: the character before the cursor
	void erase_before()
	{
		if (cursor_ == 0) {
			return;
		}
		--cursor_;
		line_.erase(cursor_, 1);
		show(left(1));
		redraw_from(cursor_);
	}

	// Delete: the character at the cursor
	void erase_at()
	{
		if (cursor_ < line_.size()) {
			line_.erase(cursor_, 1);
			redraw_from(cursor_);
		}
	}

	void move_to(const std::size_t place)
	{
		const auto to = place < line_.size() ? place : line_.size();
		show(to < cursor_ ? left(cursor_ - to) : right(to - cursor_));
		cursor_ = to;
	}

	void move_by(const int columns)
	{
		if (columns < 0 && cursor_ > 0) {
			move_to(cursor_ - 1);
		} else if (columns > 0) {
			move_to(cursor_ + 1);
		}
	}

	// Another line in its place (from the history), the cursor at its end
	void replace(const std::string &line)
	{
		move_to(0);
		line_ = line;
		cursor_ = 0;
		redraw_from(0);
		move_to(line_.size());
	}

private:
	// The line from from on shown again (the cursor at from on the screen
	// when called), then the cursor put back where it is
	void redraw_from(const std::size_t from)
	{
		std::string text = line_.substr(from);
		text += ERASE_TO_END;
		text += left(line_.size() - cursor_);
		show(text);
	}

	std::string line_;
	std::size_t cursor_ = 0;
};

// The rest of an escape sequence after ESC: '[' or 'O', parameters (digits,
// ';'), a final byte; parameters and final byte, empty when it isn't one
struct Sequence {
	std::string parameters;
	char final;
};

bool read_sequence(Sequence &sequence)
{
	char introducer;
	if (!read_byte(introducer) || (introducer != '[' && introducer != 'O')) {
		return false;
	}
	sequence.parameters.clear();
	char byte;
	while (read_byte(byte)) {
		if ((byte >= '0' && byte <= '9') || byte == ';') {
			sequence.parameters.push_back(byte);
			continue;
		}
		sequence.final = byte;
		return true;
	}
	return false;
}

// The next line typed on the terminal (in raw mode), edited here; false at
// the end (Ctrl+D on an empty line, or no more input). Left and Right move
// in the line, Home and End (and Ctrl+A, Ctrl+E) to its start and end,
// Backspace and Delete take out the character before and at the cursor,
// Up and Down go through the history.
bool edit_line(std::string &line, const History &history)
{
	using namespace std::literals;
	Editor editor;
	std::string draft;	// what was typed before going up into the history
	std::size_t shown = history.size();	// history.size(): the line being typed
	const auto go_to_history = [&](const std::size_t wanted) {
		if (shown == history.size()) {
			draft = editor.line();
		}
		shown = wanted;
		editor.replace(shown == history.size() ? draft : history[shown]);
	};
	char byte;
	while (read_byte(byte)) {
		if (byte == '\n' || byte == '\r') {
			editor.move_to(editor.line().size());
			show("\n"sv);
			line = editor.line();
			return true;
		}
		if (byte == DELETE || byte == '\b') {
			editor.erase_before();
		} else if (byte == CONTROL_A) {
			editor.move_to(0);
		} else if (byte == CONTROL_E) {
			editor.move_to(editor.line().size());
		} else if (byte == CONTROL_C) {
			editor.move_to(editor.line().size());
			show("^C\n"sv);
			line.clear();
			return true;
		} else if (byte == CONTROL_D) {
			if (editor.line().empty()) {
				show("\n"sv);
				return false;
			}
		} else if (byte == ESCAPE) {
			Sequence sequence;
			if (!read_sequence(sequence)) {
				continue;	// not one of these: ignored
			}
			const auto &number = sequence.parameters;
			if (sequence.final == 'A' && shown > 0) {
				go_to_history(shown - 1);
			} else if (sequence.final == 'B' && shown < history.size()) {
				go_to_history(shown + 1);
			} else if (sequence.final == 'C') {
				editor.move_by(1);
			} else if (sequence.final == 'D') {
				editor.move_by(-1);
			} else if (sequence.final == 'H' || (sequence.final == '~' && (number == "1" || number == "7"))) {
				editor.move_to(0);	// Home: ESC [ H, ESC O H, ESC [ 1 ~, ESC [ 7 ~
			} else if (sequence.final == 'F' || (sequence.final == '~' && (number == "4" || number == "8"))) {
				editor.move_to(editor.line().size());	// End: ESC [ F, ESC O F, ESC [ 4 ~, ESC [ 8 ~
			} else if (sequence.final == '~' && number == "3") {
				editor.erase_at();	// Delete
			}
		} else if (static_cast<unsigned char>(byte) >= ' ') {
			editor.insert(byte);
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
