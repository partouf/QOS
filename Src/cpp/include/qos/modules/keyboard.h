#pragma once

// The keyboard's events (QKernel's driver, Src/cpp/kernel/devices/keyboard.cpp):
// what a program or module finds on the topic TOPIC. Plain C++: it needs
// nothing from QOS. Open to programs:
//
//   auto keys = qos::runtime::Topic::find(keyboard::TOPIC);
//   keys.subscribe(static_cast<std::uint32_t>(channels::terminal_of(channels::IN)));	// false: no terminal
//   events::Event event;
//   while (qos::runtime::Mailbox::wait() && qos::runtime::Mailbox::receive(event)) {
//       if (event.kind == keyboard::CHAR) { keyboard::character(event) ... }
//   }
//
// Like Windows' WM_KEYDOWN / WM_CHAR: KEY_DOWN and KEY_UP say which key,
// as a logical key code (namespace keyboard::key: the USB HID usage of the
// key, keyboard page 0x07: the same for every keyboard, PS/2 or USB, and
// every layout: it names the key's place, not its character); CHAR which
// character it typed (US layout, with shift), right after its KEY_DOWN. A
// held key repeats: KEY_DOWN with REPEAT, and CHAR again. Every event of
// the topic, in order (no MERGE), with key = the terminal shown when the
// key was pressed (the module channels' terminals, Alt+F1 .. Alt+F8; 0
// before they take the screen). A program subscribes with the key of a
// terminal its IN, OUT or ERR leads to (channels::terminal_of) and hears what
// is typed while that one is on the screen; any other key, ANY too, is
// refused (events::OWN_TERMINAL): what is typed elsewhere, a passphrase, isn't
// its business.
#include <cstdint>
#include <string_view>

namespace keyboard {

constexpr std::string_view TOPIC = "keyboard";

// Kinds
constexpr std::uint32_t KEY_DOWN = 1;
constexpr std::uint32_t KEY_UP = 2;
constexpr std::uint32_t CHAR = 3;

// data[0] of KEY_DOWN / KEY_UP: the key (bits 0-15, KEY: a keyboard::key
// code, key::NONE for one the driver doesn't know), REPEAT, and the PS/2
// scan code it came from (bits 32-47, RAW_SHIFT: set 1, 0xE0 or 0xE1 in
// the high byte for a prefixed key; for diagnostics only). Of CHAR: the
// character (bits 0-7): printable ASCII, '\n' (Enter), '\b' (Backspace),
// '\t' (Tab), ESCAPE
constexpr std::uint64_t KEY = 0xFFFF;
constexpr std::uint64_t REPEAT = 1u << 16;	// KEY_DOWN of a key that is held
constexpr std::uint32_t RAW_SHIFT = 32;
constexpr char ESCAPE = 27;

// data[1]: the modifiers held (bits 0-31) and the timer tick of the key
// (bits 32-63; 100 per second, 0 without a timer)
constexpr std::uint64_t SHIFT = 1u << 0;
constexpr std::uint64_t CTRL = 1u << 1;
constexpr std::uint64_t ALT = 1u << 2;

constexpr std::uint32_t key_of(const std::uint64_t data0) { return static_cast<std::uint32_t>(data0 & KEY); }
constexpr std::uint32_t raw_scan_code(const std::uint64_t data0) { return static_cast<std::uint32_t>(data0 >> RAW_SHIFT) & 0xFFFF; }
constexpr char character(const std::uint64_t data0) { return static_cast<char>(data0 & 0xFF); }
constexpr std::uint32_t modifiers(const std::uint64_t data1) { return static_cast<std::uint32_t>(data1); }
constexpr std::uint32_t tick(const std::uint64_t data1) { return static_cast<std::uint32_t>(data1 >> 32); }

// keyboard::key_changed(key, released): a key of another keyboard than the
// PS/2 one (the module usb's) went down or up (a keyboard::key code); the
// topic gets it as from the PS/2 keyboard (KEY_DOWN with REPEAT if it is
// held already, CHAR, the terminal keys), without a scan code. Modules only
// (QKernel's module keyboard, Src/cpp/kernel/modules/keyboard_module.cpp; link
// against Output/libkeyboard.so).
void key_changed(std::uint32_t key, bool released);

// The keyboards' lights. keyboard::set_lights(lights): those that are on, on
// every keyboard; returns at once, called again until the PS/2 keyboard took
// them (the module channels does, for the terminal shown).
// keyboard::lights() -> the ones asked for last (the module usb sets its
// keyboards' by them). Modules only.
constexpr std::uint32_t NUM_LOCK_LIGHT = 1u << 0;	// the bits as USB keyboards have them
constexpr std::uint32_t CAPS_LOCK_LIGHT = 1u << 1;
constexpr std::uint32_t SCROLL_LOCK_LIGHT = 1u << 2;
void set_lights(std::uint32_t lights);
std::uint32_t lights();

// The special keys (volume, play, ...) have a topic of their own: they type
// nothing, and their codes are another list's (HID Usage Tables, the
// consumer page 0x0C, where 0xE2 is mute, not left Alt). KEY_DOWN (with
// REPEAT while one is held) and KEY_UP, data and key as above, the code one
// of namespace keyboard::special or another of that page. The module hotkeys
// has them do something.
constexpr std::string_view SPECIAL_TOPIC = "keyboard.special";

// keyboard::special_changed(key, released): as key_changed, for a special
// key of another keyboard than the PS/2 one. Modules only.
void special_changed(std::uint32_t key, bool released);

namespace special {

constexpr std::uint32_t NEXT = 0xB5;
constexpr std::uint32_t PREVIOUS = 0xB6;
constexpr std::uint32_t STOP = 0xB7;
constexpr std::uint32_t PLAY_PAUSE = 0xCD;
constexpr std::uint32_t MUTE = 0xE2;
constexpr std::uint32_t VOLUME_UP = 0xE9;
constexpr std::uint32_t VOLUME_DOWN = 0xEA;

} // namespace special

// The logical key codes: USB HID usages, keyboard page 0x07 (HID Usage
// Tables, chapter 10). The letters and digits are named by the key's place
// on a US keyboard.
namespace key {

constexpr std::uint32_t NONE = 0;
constexpr std::uint32_t A = 0x04;	// .. Z = 0x1D, in alphabetical order
constexpr std::uint32_t Z = 0x1D;
constexpr std::uint32_t letter(const char lower) { return A + static_cast<std::uint32_t>(lower - 'a'); }	// letter('c')
constexpr std::uint32_t DIGIT_1 = 0x1E;	// .. DIGIT_9 = 0x26
constexpr std::uint32_t DIGIT_0 = 0x27;
constexpr std::uint32_t ENTER = 0x28;
constexpr std::uint32_t ESCAPE = 0x29;
constexpr std::uint32_t BACKSPACE = 0x2A;
constexpr std::uint32_t TAB = 0x2B;
constexpr std::uint32_t SPACE = 0x2C;
constexpr std::uint32_t MINUS = 0x2D;
constexpr std::uint32_t EQUAL = 0x2E;
constexpr std::uint32_t LEFT_BRACKET = 0x2F;
constexpr std::uint32_t RIGHT_BRACKET = 0x30;
constexpr std::uint32_t BACKSLASH = 0x31;
constexpr std::uint32_t SEMICOLON = 0x33;
constexpr std::uint32_t APOSTROPHE = 0x34;
constexpr std::uint32_t GRAVE = 0x35;
constexpr std::uint32_t COMMA = 0x36;
constexpr std::uint32_t PERIOD = 0x37;
constexpr std::uint32_t SLASH = 0x38;
constexpr std::uint32_t CAPS_LOCK = 0x39;
constexpr std::uint32_t F1 = 0x3A;	// .. F12 = 0x45
constexpr std::uint32_t F12 = 0x45;
constexpr std::uint32_t PRINT_SCREEN = 0x46;
constexpr std::uint32_t SCROLL_LOCK = 0x47;
constexpr std::uint32_t PAUSE = 0x48;
constexpr std::uint32_t INSERT = 0x49;
constexpr std::uint32_t HOME = 0x4A;
constexpr std::uint32_t PAGE_UP = 0x4B;
constexpr std::uint32_t DELETE = 0x4C;
constexpr std::uint32_t END = 0x4D;
constexpr std::uint32_t PAGE_DOWN = 0x4E;
constexpr std::uint32_t RIGHT = 0x4F;
constexpr std::uint32_t LEFT = 0x50;
constexpr std::uint32_t DOWN = 0x51;
constexpr std::uint32_t UP = 0x52;
constexpr std::uint32_t NUM_LOCK = 0x53;
constexpr std::uint32_t KEYPAD_SLASH = 0x54;
constexpr std::uint32_t KEYPAD_ASTERISK = 0x55;
constexpr std::uint32_t KEYPAD_MINUS = 0x56;
constexpr std::uint32_t KEYPAD_PLUS = 0x57;
constexpr std::uint32_t KEYPAD_ENTER = 0x58;
constexpr std::uint32_t KEYPAD_1 = 0x59;	// .. KEYPAD_9 = 0x61
constexpr std::uint32_t KEYPAD_9 = 0x61;
constexpr std::uint32_t KEYPAD_0 = 0x62;
constexpr std::uint32_t KEYPAD_PERIOD = 0x63;
constexpr std::uint32_t NON_US_BACKSLASH = 0x64;	// the extra key left of Z on ISO keyboards
constexpr std::uint32_t MENU = 0x65;	// "Application"
constexpr std::uint32_t LEFT_CTRL = 0xE0;
constexpr std::uint32_t LEFT_SHIFT = 0xE1;
constexpr std::uint32_t LEFT_ALT = 0xE2;
constexpr std::uint32_t LEFT_GUI = 0xE3;	// Windows key
constexpr std::uint32_t RIGHT_CTRL = 0xE4;
constexpr std::uint32_t RIGHT_SHIFT = 0xE5;
constexpr std::uint32_t RIGHT_ALT = 0xE6;	// AltGr
constexpr std::uint32_t RIGHT_GUI = 0xE7;
constexpr std::uint32_t COUNT = 0x100;	// every code is below this

} // namespace key

} // namespace keyboard
