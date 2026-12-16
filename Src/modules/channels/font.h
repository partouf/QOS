#pragma once
// The font of the text screen, for drawing letters into a picture: copied
// once from the VGA's memory, where the firmware put it (CP437)

#include <cstdint>

namespace channels::font {

constexpr std::uint32_t WIDTH = 8;
constexpr std::uint32_t MOST_ROWS = 32;

// Read it, while the screen still is VGA text and nobody else uses it
void load();

// The rows of a letter (as VGA text draws them: 16 usually), 0 before load()
std::uint32_t height();

// A character's rows, a byte each, the leftmost pixel in bit 7
const std::uint8_t *rows_of(std::uint8_t character);

} // namespace channels::font
