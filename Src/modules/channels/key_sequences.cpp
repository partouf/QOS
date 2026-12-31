// The bytes a key sends, as an xterm (see key_sequences.h)
#include "key_sequences.h"
#include "qos/modules/keyboard.h"

#include <cstdint>
#include <string>

namespace qos::channels::keys::detail {

namespace key = ::keyboard::key;

constexpr char ESC = 0x1B;
constexpr char DEL = 0x7F;
constexpr char CTRL_OFFSET = 0x60;	// Ctrl+letter = the lower-case letter - 0x60 (1 .. 26)

// xterm's modifier parameter: 1 + Shift 1 + Alt 2 + Ctrl 4; 1: none
std::uint32_t modifier_parameter(const std::uint32_t modifiers)
{
	return 1 + ((modifiers & ::keyboard::SHIFT) != 0 ? 1 : 0) + ((modifiers & ::keyboard::ALT) != 0 ? 2 : 0)
		+ ((modifiers & ::keyboard::CTRL) != 0 ? 4 : 0);
}

// A key of the cursor kind (arrows, Home, End, F1..F4): its final letter,
// whether it is one of the cursor keys (DECCKM switches those), 0 if not
// of this kind
char cursor_final(const std::uint32_t logical, bool &switched_by_decckm)
{
	switched_by_decckm = true;
	switch (logical) {
	case key::UP: return 'A';
	case key::DOWN: return 'B';
	case key::RIGHT: return 'C';
	case key::LEFT: return 'D';
	case key::HOME: return 'H';
	case key::END: return 'F';
	default: break;
	}
	switched_by_decckm = false;
	if (logical >= key::F1 && logical < key::F1 + 4) {
		return static_cast<char>('P' + (logical - key::F1));
	}
	return 0;
}

// A key of the tilde kind (ESC [ n ~): its number, 0 if not of this kind
std::uint32_t tilde_number(const std::uint32_t logical)
{
	constexpr std::uint32_t F5_TO_F12[] = {15, 17, 18, 19, 20, 21, 23, 24};
	switch (logical) {
	case key::INSERT: return 2;
	case key::DELETE: return 3;
	case key::PAGE_UP: return 5;
	case key::PAGE_DOWN: return 6;
	default: break;
	}
	if (logical >= key::F1 + 4 && logical <= key::F12) {
		return F5_TO_F12[logical - (key::F1 + 4)];
	}
	return 0;
}

// The navigation keys printed on the keypad's keys
std::uint32_t keypad_as_navigation(const std::uint32_t logical)
{
	switch (logical) {
	case key::KEYPAD_1: return key::END;
	case key::KEYPAD_1 + 1: return key::DOWN;
	case key::KEYPAD_1 + 2: return key::PAGE_DOWN;
	case key::KEYPAD_1 + 3: return key::LEFT;
	case key::KEYPAD_1 + 5: return key::RIGHT;
	case key::KEYPAD_1 + 6: return key::HOME;
	case key::KEYPAD_1 + 7: return key::UP;
	case key::KEYPAD_9: return key::PAGE_UP;
	case key::KEYPAD_0: return key::INSERT;
	case key::KEYPAD_PERIOD: return key::DELETE;
	default: return logical;
	}
}

// What a key that types (or controls) one byte sends; false if it isn't one
bool one_byte(const std::uint32_t logical, const std::uint32_t modifiers, const char typed, const bool is_num_lock_on,
	char &byte)
{
	const bool ctrl = (modifiers & ::keyboard::CTRL) != 0;
	switch (logical) {
	case key::ENTER:
	case key::KEYPAD_ENTER: byte = '\r'; return true;
	case key::BACKSPACE: byte = DEL; return true;
	case key::ESCAPE: byte = ESC; return true;
	case key::TAB: byte = '\t'; return true;	// Shift+Tab: the caller's, a sequence
	default: break;
	}
	if (ctrl) {
		if (logical >= key::A && logical <= key::Z) {
			byte = static_cast<char>('a' + (logical - key::A) - CTRL_OFFSET);
			return true;
		}
		switch (logical) {
		case key::LEFT_BRACKET: byte = 27; return true;
		case key::BACKSLASH: byte = 28; return true;
		case key::RIGHT_BRACKET: byte = 29; return true;
		case key::SPACE: byte = 0; return true;
		default: break;
		}
	}
	const char keypad = keypad_character(logical, modifiers, is_num_lock_on);
	if (keypad != 0) {
		byte = keypad;
		return true;
	}
	if (typed != 0) {
		byte = typed;
		return true;
	}
	return false;
}

} // namespace qos::channels::keys::detail

namespace qos::channels::keys {

char keypad_character(const std::uint32_t key, const std::uint32_t modifiers, const bool is_num_lock_on)
{
	namespace codes = ::keyboard::key;
	switch (key) {
	case codes::KEYPAD_SLASH: return '/';
	case codes::KEYPAD_ASTERISK: return '*';
	case codes::KEYPAD_MINUS: return '-';
	case codes::KEYPAD_PLUS: return '+';
	case codes::KEYPAD_ENTER: return '\n';
	default: break;
	}
	if (!is_num_lock_on || (modifiers & ::keyboard::SHIFT) != 0) {
		return 0;
	}
	if (key >= codes::KEYPAD_1 && key <= codes::KEYPAD_9) {
		return static_cast<char>('1' + (key - codes::KEYPAD_1));
	}
	return key == codes::KEYPAD_0 ? '0' : key == codes::KEYPAD_PERIOD ? '.' : 0;
}

bool sequence(const std::uint32_t key, const std::uint32_t modifiers, const char typed, const Modes modes, std::string &out)
{
	namespace detail = keys::detail;
	const bool types = keypad_character(key, modifiers, modes.is_num_lock_on) != 0;
	const auto logical = types ? key : detail::keypad_as_navigation(key);
	// Shift only chose navigation over the digit then
	const bool is_shift_used = modes.is_num_lock_on && logical != key;
	const auto parameter = detail::modifier_parameter(is_shift_used ? modifiers & ~static_cast<std::uint32_t>(::keyboard::SHIFT) : modifiers);
	if (logical == ::keyboard::key::TAB && (modifiers & ::keyboard::SHIFT) != 0) {
		out += "\x1b[Z";
		return true;
	}
	bool switched_by_decckm = false;
	if (const char final = detail::cursor_final(logical, switched_by_decckm); final != 0) {
		if (parameter != 1) {
			out += "\x1b[1;" + std::to_string(parameter) + final;
		} else {
			out += detail::ESC;
			out += switched_by_decckm && !modes.application_cursor ? '[' : 'O';
			out += final;
		}
		return true;
	}
	if (const auto number = detail::tilde_number(logical); number != 0) {
		out += "\x1b[" + std::to_string(number);
		if (parameter != 1) {
			out += ";" + std::to_string(parameter);
		}
		out += '~';
		return true;
	}
	char byte = 0;
	if (!detail::one_byte(logical, modifiers, typed, modes.is_num_lock_on, byte)) {
		return false;
	}
	if ((modifiers & ::keyboard::ALT) != 0) {
		out += detail::ESC;	// Alt+key: ESC, then the key (xterm's metaSendsEscape)
	}
	out += byte;
	return true;
}

} // namespace qos::channels::keys
