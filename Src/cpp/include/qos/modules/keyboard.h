#pragma once

// The keyboard's events (QKernel's driver, Src/cpp/kernel/keyboard.cpp):
// what a program or module finds on the topic TOPIC. Plain C++: it needs
// nothing from QOS. Open to programs:
//
//   auto keys = qos::runtime::Topic::find(keyboard::TOPIC);
//   keys.subscribe(0);	// the keys for terminal 0
//   events::Event event;
//   while (qos::runtime::Mailbox::wait() && qos::runtime::Mailbox::receive(event)) {
//       if (event.kind == keyboard::CHAR) { keyboard::character(event) ... }
//   }
//
// Like Windows' WM_KEYDOWN / WM_CHAR: KEY_DOWN and KEY_UP say which key
// (layout-independent: its scan code), CHAR which character it typed (US
// layout, with shift), right after its KEY_DOWN. A held key repeats:
// KEY_DOWN with REPEAT, and CHAR again. Every event of the topic, in order
// (no MERGE), with key = the terminal shown when the key was pressed (the
// module channels' terminals, Alt+F1 .. Alt+F4; 0 before they take the
// screen): subscribe with the key of the terminal the program writes to,
// so it only hears what is typed while that one is on the screen.

#include <cstdint>
#include <string_view>

namespace keyboard {

constexpr std::string_view TOPIC = "keyboard";

// Kinds
constexpr std::uint32_t KEY_DOWN = 1;
constexpr std::uint32_t KEY_UP = 2;
constexpr std::uint32_t CHAR = 3;

// data[0] of KEY_DOWN / KEY_UP: the set 1 scan code (bits 0-7) and flags;
// of CHAR: the character (bits 0-7): printable ASCII, '\n' (Enter), '\b'
// (Backspace), '\t' (Tab), ESCAPE
constexpr std::uint64_t SCAN_CODE = 0xFF;
constexpr std::uint64_t EXTENDED = 1u << 8;	// an E0 key (arrows, right ctrl, ...)
constexpr std::uint64_t REPEAT = 1u << 9;	// KEY_DOWN of a key that is held
constexpr char ESCAPE = 27;

// data[1]: the modifiers held (bits 0-31) and the timer tick of the key
// (bits 32-63; 100 per second, 0 without a timer)
constexpr std::uint64_t SHIFT = 1u << 0;
constexpr std::uint64_t CTRL = 1u << 1;
constexpr std::uint64_t ALT = 1u << 2;

constexpr std::uint32_t scan_code(const std::uint64_t data0) { return static_cast<std::uint32_t>(data0 & SCAN_CODE); }
constexpr char character(const std::uint64_t data0) { return static_cast<char>(data0 & 0xFF); }
constexpr std::uint32_t modifiers(const std::uint64_t data1) { return static_cast<std::uint32_t>(data1); }
constexpr std::uint32_t tick(const std::uint64_t data1) { return static_cast<std::uint32_t>(data1 >> 32); }

} // namespace keyboard
