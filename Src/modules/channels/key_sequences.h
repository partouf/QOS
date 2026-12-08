#pragma once
// The bytes a key sends in a terminal's raw mode, as an xterm sends them
// (Docs/Ncurses.md, "The key sequences"): plain C++ on the logical key
// codes of qos/modules/keyboard.h, so tools/tests builds it for the host.
// Not used yet: the module channels gets raw mode later.
//
//   std::string bytes;
//   if (qos::channels::keys::sequence(keyboard::key::UP, 0, 0, {}, bytes)) {
//       bytes == "\x1b[A"
//   }
//
// What QOS keeps for itself (Alt+F1 .. Alt+F8, Shift+PageUp/PageDown) the
// caller drops before; this only says what a key would send.

#include <cstdint>
#include <string>

namespace qos::channels::keys {

// The terminal's modes the output side switches (the escape sequence parser)
struct Modes {
	bool application_cursor = false;	// DECCKM (CSI ?1h): arrows, Home, End as ESC O x
};

// The bytes for key (a keyboard::key code) with modifiers
// (keyboard::SHIFT/CTRL/ALT) that typed the character typed (CHAR's, 0 if
// none), appended to out; false if the key sends nothing (a modifier alone,
// Caps Lock, an unknown key)
bool sequence(std::uint32_t key, std::uint32_t modifiers, char typed, Modes modes, std::string &out);

} // namespace qos::channels::keys
