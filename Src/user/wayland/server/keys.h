#pragma once

// QOS's keys (keyboard::key codes, which are USB's) as Wayland's clients
// want them: Linux's (evdev) key codes, and XKB's modifier masks as the
// keymap the server sends defines them (Shift, Control, Mod1 for Alt, Mod2 for Num Lock).

#include <cstdint>
#include <optional>

namespace wayland::server::keys {

// Linux's code; nullopt for a key it has none for
std::optional<std::uint32_t> linux_code(std::uint32_t key);

// XKB's depressed modifiers from QOS's (keyboard::SHIFT, CTRL, ALT)
std::uint32_t xkb_modifiers(std::uint32_t modifiers);

// XKB's locked modifiers
std::uint32_t xkb_locks(bool is_num_lock_on);

} // namespace wayland::server::keys
