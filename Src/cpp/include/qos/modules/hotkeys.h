#pragma once

// The interface of the module hotkeys (Src/modules/hotkeys/): has the
// keyboard's special keys (keyboard::SPECIAL_TOPIC: volume, play, ...) do
// something, as etc/hotkeys.conf says. Plain C++: it needs nothing from QOS.

namespace hotkeys {

// hotkeys::reload() -> whether etc/hotkeys.conf could be read; then it counts
// from now on. Without it, what counted before stays. Lines that are wrong
// are named on the screen and left out. For modules and programs of clearances
// 0 to 2.
[[nodiscard]] bool reload();

} // namespace hotkeys
