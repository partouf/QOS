// Host test of the module channels' key table (Src/modules/channels/
// key_sequences.h; tools/tests/run.sh): what each key sends, as an xterm
// (Docs/Ncurses.md, "The key sequences").
#include "key_sequences.h"
#include "qos/modules/keyboard.h"

#include <cstdio>
#include <string>

namespace {

int checks = 0;
int failed = 0;

namespace key = keyboard::key;
namespace keys = qos::channels::keys;

std::string printable(const std::string &bytes)
{
	std::string text;
	for (const unsigned char c : bytes) {
		char hex[8];
		std::snprintf(hex, sizeof(hex), c < 0x20 || c >= 0x7F ? "\\x%02X" : "%c", c);
		text += hex;
	}
	return text;
}

// key with modifiers and typed sends expected (nothing: sends nothing)
void check(const std::uint32_t logical, const std::uint32_t modifiers, const char typed, const std::string &expected,
	const keys::Modes modes = {})
{
	++checks;
	std::string out;
	const bool sends = keys::sequence(logical, modifiers, typed, modes, out);
	if (sends != !expected.empty() || out != expected) {
		++failed;
		std::printf("FAILED: key 0x%02X, modifiers %u, typed %d: \"%s\", expected \"%s\"\n", logical, modifiers, typed,
			printable(out).c_str(), printable(expected).c_str());
	}
}

constexpr std::uint32_t SHIFT = keyboard::SHIFT;
constexpr std::uint32_t CTRL = keyboard::CTRL;
constexpr std::uint32_t ALT = keyboard::ALT;

void test_characters()
{
	check(key::A, 0, 'a', "a");
	check(key::A, SHIFT, 'A', "A");
	check(key::DIGIT_1, SHIFT, '!', "!");
	check(key::SPACE, 0, ' ', " ");
	check(key::ENTER, 0, '\n', "\r");
	check(key::KEYPAD_ENTER, 0, 0, "\r");
	check(key::BACKSPACE, 0, '\b', "\x7F");
	check(key::TAB, 0, '\t', "\t");
	check(key::TAB, SHIFT, '\t', "\x1b[Z");
	check(key::ESCAPE, 0, keyboard::ESCAPE, "\x1b");
}

void test_control_and_alt()
{
	check(key::letter('c'), CTRL, 'c', "\x03");
	check(key::A, CTRL, 'a', "\x01");
	check(key::Z, CTRL, 'z', "\x1A");
	check(key::LEFT_BRACKET, CTRL, '[', "\x1b");
	check(key::BACKSLASH, CTRL, '\\', "\x1C");
	check(key::RIGHT_BRACKET, CTRL, ']', "\x1D");
	check(key::SPACE, CTRL, ' ', std::string(1, '\0'));
	check(key::letter('x'), ALT, 'x', "\x1bx");
	check(key::letter('x'), ALT | CTRL, 'x', "\x1b\x18");
}

void test_cursor_keys()
{
	check(key::UP, 0, 0, "\x1b[A");
	check(key::DOWN, 0, 0, "\x1b[B");
	check(key::RIGHT, 0, 0, "\x1b[C");
	check(key::LEFT, 0, 0, "\x1b[D");
	check(key::HOME, 0, 0, "\x1b[H");
	check(key::END, 0, 0, "\x1b[F");
	const keys::Modes application{.application_cursor = true};
	check(key::UP, 0, 0, "\x1bOA", application);
	check(key::HOME, 0, 0, "\x1bOH", application);
	check(key::RIGHT, CTRL, 0, "\x1b[1;5C");
	check(key::RIGHT, CTRL, 0, "\x1b[1;5C", application);	// with modifiers always CSI
	check(key::UP, SHIFT | ALT, 0, "\x1b[1;4A");
}

void test_function_keys()
{
	check(key::F1, 0, 0, "\x1bOP");
	check(key::F1 + 3, 0, 0, "\x1bOS");
	check(key::F1, SHIFT, 0, "\x1b[1;2P");
	check(key::F1 + 4, 0, 0, "\x1b[15~");
	check(key::F1 + 5, 0, 0, "\x1b[17~");
	check(key::F1 + 9, 0, 0, "\x1b[21~");
	check(key::F1 + 10, 0, 0, "\x1b[23~");
	check(key::F12, 0, 0, "\x1b[24~");
	check(key::F1 + 4, SHIFT, 0, "\x1b[15;2~");
	check(key::INSERT, 0, 0, "\x1b[2~");
	check(key::DELETE, 0, 0, "\x1b[3~");
	check(key::PAGE_UP, 0, 0, "\x1b[5~");
	check(key::PAGE_DOWN, CTRL, 0, "\x1b[6;5~");
}

void test_keypad()
{
	check(key::KEYPAD_1 + 7, 0, 0, "\x1b[A");	// 8: up
	check(key::KEYPAD_1 + 6, 0, 0, "\x1b[H");	// 7: Home
	check(key::KEYPAD_9, 0, 0, "\x1b[5~");
	check(key::KEYPAD_0, 0, 0, "\x1b[2~");
	check(key::KEYPAD_PERIOD, 0, 0, "\x1b[3~");
	check(key::KEYPAD_1 + 4, 0, 0, "");	// 5: nothing
	check(key::KEYPAD_ASTERISK, 0, '*', "*");
	check(key::KEYPAD_PLUS, 0, 0, "+");
	check(key::KEYPAD_SLASH, 0, 0, "/");
}

void test_num_lock()
{
	const keys::Modes on{.is_num_lock_on = true};
	check(key::KEYPAD_1, 0, 0, "1", on);
	check(key::KEYPAD_1 + 4, 0, 0, "5", on);
	check(key::KEYPAD_9, 0, 0, "9", on);
	check(key::KEYPAD_0, 0, 0, "0", on);
	check(key::KEYPAD_PERIOD, 0, 0, ".", on);
	check(key::KEYPAD_1, ALT, 0, "\x1b" "1", on);
	check(key::KEYPAD_ENTER, 0, 0, "\r", on);
	check(key::KEYPAD_MINUS, SHIFT, 0, "-", on);
	check(key::KEYPAD_1 + 6, SHIFT, 0, "\x1b[H", on);	// Shift navigates, and is used up
	check(key::KEYPAD_1 + 6, SHIFT | CTRL, 0, "\x1b[1;5H", on);
	check(key::KEYPAD_1 + 6, SHIFT, 0, "\x1b[1;2H");
	check(key::HOME, SHIFT, 0, "\x1b[1;2H", on);
	check(key::NUM_LOCK, 0, 0, "", on);
	const auto typed = [](const std::uint32_t code, const std::uint32_t modifiers, const bool is_on, const char expected) {
		++checks;
		if (keys::keypad_character(code, modifiers, is_on) != expected) {
			++failed;
			std::printf("FAILED: keypad_character(0x%02X)\n", code);
		}
	};
	typed(key::KEYPAD_ENTER, 0, false, '\n');
	typed(key::KEYPAD_1 + 1, 0, true, '2');
	typed(key::KEYPAD_1 + 1, 0, false, 0);
	typed(key::KEYPAD_1 + 1, SHIFT, true, 0);
	typed(key::DIGIT_1, 0, true, 0);
}

void test_nothing()
{
	check(key::LEFT_SHIFT, SHIFT, 0, "");
	check(key::LEFT_CTRL, CTRL, 0, "");
	check(key::CAPS_LOCK, 0, 0, "");
	check(key::NONE, 0, 0, "");
}

} // namespace

int main()
{
	test_characters();
	test_control_and_alt();
	test_cursor_keys();
	test_function_keys();
	test_keypad();
	test_num_lock();
	test_nothing();
	std::printf("key_sequences: %d checks, %d failed\n", checks, failed);
	return failed == 0 ? 0 : 1;
}
