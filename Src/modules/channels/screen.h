#pragma once
// The module channels' screen: one terminal is shown (QKernel hands the
// screen over with take once the modules are there), as VGA text or in a
// picture (canvas.h): its grid's cells, or rows of its scrollback while the
// view is scrolled back. Its state has a lock of
// its own, taken after a terminal's.

#include "terminals.h"

#include <cstdint>
#include <string_view>

namespace channels::screen {

// Terminal index was written to (its lock held): drawn anew if it is shown
// and not scrolled back (only the cells that changed reach the screen)
void show_written(std::uint32_t index, const terminals::Terminal &terminal);

// Show terminal index (drawn anew); false before take() or past the last
bool show(std::uint32_t index);

// The terminal shown (0 before take())
std::uint32_t shown();

// The shown terminal's view lines further back (negative: forward)
void scroll(std::int32_t lines);

// Take the screen from QKernel: what it shows up to cursor (row * 80 +
// column) becomes terminal 0's lines, and terminal 0 is shown
void take(std::uint32_t cursor);

// The terminals in a picture from now on, or as VGA text again
bool use_picture(const Picture &picture);
void use_text();

// channels::cover, draw_rows, the hidden picture, picture_size
void cover(std::uint32_t index, bool is_covered);
bool draw_rows(std::uint32_t index, std::uint32_t row, std::uint32_t rows, const std::uint8_t *pixels, std::uint32_t pitch);
bool has_hidden();
bool draw_hidden(std::uint32_t index, std::uint32_t row, std::uint32_t rows, const std::uint8_t *pixels, std::uint32_t pitch);
bool flip(std::uint32_t index);
bool is_flipping();
bool picture_size(PictureSize &size);

// What fits on it
Size size();

// What waits to be drawn, a part at a time: for the boot processor's loop
void draw_waiting();

} // namespace channels::screen
