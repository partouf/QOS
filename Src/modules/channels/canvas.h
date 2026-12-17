#pragma once
// Where the screen's cells are drawn: VGA text memory, or a picture a card's
// module gave (channels::Picture). A cell is as VGA text has it: the
// character in the low byte, its colours in the high one. All under the
// screen's lock.

#include "qos/modules/channels.h"

#include <cstdint>

namespace channels::canvas {

constexpr std::uint32_t TEXT_COLUMNS = 80;	// VGA text

void use_text();
// False if no letter fits in it, or the font isn't there
bool use_picture(const Picture &picture);
bool is_picture();

// The size of the one in use, in cells (VGA text: rows as the terminal has them)
std::uint32_t columns();
std::uint32_t rows();

void draw(std::uint32_t column, std::uint32_t row, std::uint16_t cell, bool has_cursor);

// Rows of pixels, as wide as the picture, from from on, pitch bytes apart
void draw_rows(std::uint32_t row, std::uint32_t count, const std::uint8_t *from, std::uint32_t pitch);
// The same into the hidden picture (has_hidden), and that one shown
void draw_hidden(std::uint32_t row, std::uint32_t count, const std::uint8_t *from, std::uint32_t pitch);
bool has_hidden();
void flip();
bool is_flipping();
PictureSize picture_size();	// only of a picture

// Everything black (a picture's margins too)
void clear();

// The text screen back on the machine's screen, for QKernel's last words:
// without any lock, whatever else goes on
void leave_picture();

} // namespace channels::canvas
