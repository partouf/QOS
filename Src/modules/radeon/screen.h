#pragma once
// Pictures instead of the text screen. No mode is set: the firmware left the
// display controller with one (from its logo) and only has the VGA part's
// text shown instead of it. Two pictures in the card's memory: one is shown,
// the other drawn in by the copy engine.
#include "cards.h"

#include <cstdint>
#include <span>

namespace radeon::screen {

struct Area {
	std::uint32_t x;
	std::uint32_t y;
	std::uint32_t width;
	std::uint32_t height;
};

// Both pictures black, one of them on the screen
Result on(const cards::Found &card, Screen &screen);
// The text again, as it is by now
Result off(const cards::Found &card);

// Whether pictures are on (then measure() would draw over them)
bool is_on();

// In the picture that isn't shown; what lies outside it is left out
Result fill(const cards::Found &card, Area area, std::uint32_t colour);
// That area of the shown picture to x, y in the other, where it must fit
Result copy(const cards::Found &card, Area from, std::uint32_t x, std::uint32_t y);
// Pixels from the processor, rows of width one after the other
Result put(const cards::Found &card, std::uint32_t x, std::uint32_t y, std::uint32_t width, std::span<const char> pixels);

// The terminals drawn in a picture instead of VGA text, and back
Result text_on(const cards::Found &card);
Result text_off(const cards::Found &card);

// Show the other picture, from the next frame on (waits for that); drawing
// goes into the one shown until now
Result flip(const cards::Found &card);

} // namespace radeon::screen
