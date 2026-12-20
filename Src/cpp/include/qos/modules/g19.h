#pragma once

// The interface of the module g19 (Src/modules/g19/g19_module.cpp): the
// Logitech G19's LCD (USB 046d:c229, claimed from usb; Docs/Usb.md), a
// panel of 320x240. Programs draw on it through the device fb1 (/dev/fb1):
// a picture of 320x240 pixels in RGB565 (red in the top 5 bits), row after
// row, 153600 bytes; after every write the whole picture goes to the
// panel, on the writer's core. Whoever writes gets the panel: two programs
// writing at once give a mixed picture. Without a G19 (or its power
// adapter, which the LCD needs) there is no fb1. Plain C++: it needs
// nothing from QOS.

#include <cstdint>
#include <string_view>

namespace g19 {

constexpr std::uint32_t WIDTH = 320;
constexpr std::uint32_t HEIGHT = 240;

// Its keys, as events (qos/modules/events.h) on the topic KEYS_TOPIC, open
// to programs: kind KEY_DOWN or KEY_UP, key a Key. The LCD's own keys, the
// G-keys and the M-keys. They don't repeat.
constexpr std::string_view KEYS_TOPIC = "g19.keys";
constexpr std::uint32_t KEY_DOWN = 1;
constexpr std::uint32_t KEY_UP = 2;
enum class Key : std::uint32_t {
	SETTINGS = 1, BACK, MENU, OK, RIGHT, LEFT, DOWN, UP,	// next to the LCD
	G1, G2, G3, G4, G5, G6, G7, G8, G9, G10, G11, G12,
	M1, M2, M3, MR,
};

// g19::brightness(level) -> whether the LCD took its backlight's
// brightness, level 0 (dark) to 100
[[nodiscard]] bool brightness(std::uint32_t level);

} // namespace g19
