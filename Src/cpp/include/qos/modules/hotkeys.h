#pragma once

// The interface of the module hotkeys (Src/modules/hotkeys/): has the
// keyboard's special keys (keyboard::SPECIAL_TOPIC: volume, play, ...) do
// something, as etc/hotkeys.conf says. Plain C++: it needs nothing from QOS.

#include <cstdint>
#include <span>

namespace hotkeys {

// hotkeys::reload() -> whether etc/hotkeys.conf could be read; then it counts
// from now on. Without it, what counted before stays. Lines that are wrong
// are named on the screen and left out. For modules and programs of clearances
// 0 to 2.
[[nodiscard]] bool reload();

// hotkeys::add_sound(sound): what the volume keys work on (the module hdaudio,
// when it starts; a machine without sound may lack it), exactly the struct's
// bytes. For modules only. Call the overload below.
struct Sound {
	void (*change_volume)(std::int32_t amount);	// louder also ends the muting
	void (*switch_muted)();
};
void add_sound(std::span<const char> sound);

inline void add_sound(const Sound &sound)
{
	hotkeys::add_sound(std::span<const char>{reinterpret_cast<const char *>(&sound), sizeof(sound)});
}

} // namespace hotkeys
