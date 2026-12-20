// Cells drawn (see canvas.h)
#include "canvas.h"
#include "font.h"
#include "terminals.h"

#include "qos/memory.h"

#include <cstdint>
#include <utility>

namespace channels::canvas::detail {

constexpr std::uintptr_t VGA_TEXT = qos::low_memory(0xB8000);

Picture picture;	// pixels 0: VGA text. No member initialisers: zero, in .bss

// The VGA's 16 colours
constexpr std::uint32_t COLOURS[] = {
	0x000000, 0x0000AA, 0x00AA00, 0x00AAAA, 0xAA0000, 0xAA00AA, 0xAA5500, 0xAAAAAA,
	0x555555, 0x5555FF, 0x55FF55, 0x55FFFF, 0xFF5555, 0xFF55FF, 0xFFFF55, 0xFFFFFF,
};

volatile std::uint32_t *pixels_of_row(const std::uint32_t y)
{
	return reinterpret_cast<volatile std::uint32_t *>(picture.pixels + y * picture.pitch);
}

// Rows of pixels into the picture that begins at to
void copy_rows(const std::uintptr_t to, const std::uint32_t row, const std::uint32_t count, const std::uint8_t *from,
	const std::uint32_t pitch)
{
	for (std::uint32_t i = 0; i < count && row + i < picture.height; ++i) {
		memcpy(reinterpret_cast<void *>(to + (row + i) * picture.pitch), from + i * pitch,
			picture.width * sizeof(std::uint32_t));
	}
}

} // namespace channels::canvas::detail

namespace channels::canvas {

void use_text()
{
	detail::picture.pixels = 0;
}

bool use_picture(const Picture &picture)
{
	if (picture.pixels == 0 || font::height() == 0 || picture.width < font::WIDTH || picture.height < font::height()
		|| picture.pitch < picture.width * sizeof(std::uint32_t)) {
		return false;
	}
	detail::picture = picture;
	return true;
}

bool is_picture()
{
	return detail::picture.pixels != 0;
}

std::uint32_t columns()
{
	return is_picture() ? detail::picture.width / font::WIDTH : TEXT_COLUMNS;
}

std::uint32_t rows()
{
	return is_picture() ? detail::picture.height / font::height() : terminals::SCREEN_LINES;
}

void draw(const std::uint32_t column, const std::uint32_t row, const std::uint16_t cell, const bool has_cursor)
{
	if (!is_picture()) {
		reinterpret_cast<volatile std::uint16_t *>(detail::VGA_TEXT)[row * TEXT_COLUMNS + column] = cell;
		return;	// the cursor is the hardware's
	}
	constexpr std::uint32_t CURSOR_ROWS = 2;	// an underline
	const auto front = detail::COLOURS[cell >> 8 & 0xF];
	const auto back = detail::COLOURS[cell >> 12 & 0xF];
	const auto *const letter = font::rows_of(static_cast<std::uint8_t>(cell));
	for (std::uint32_t line = 0; line < font::height(); ++line) {
		auto *const pixels = detail::pixels_of_row(row * font::height() + line) + column * font::WIDTH;
		const std::uint32_t bits = has_cursor && line + CURSOR_ROWS >= font::height() ? 0xFF : letter[line];
		for (std::uint32_t x = 0; x < font::WIDTH; ++x) {
			pixels[x] = (bits << x & 0x80) != 0 ? front : back;
		}
	}
}

void draw_rows(const std::uint32_t row, const std::uint32_t count, const std::uint8_t *from, const std::uint32_t pitch)
{
	detail::copy_rows(detail::picture.pixels, row, count, from, pitch);
}

void draw_hidden(const std::uint32_t row, const std::uint32_t count, const std::uint8_t *from, const std::uint32_t pitch)
{
	detail::copy_rows(detail::picture.hidden, row, count, from, pitch);
}

bool has_hidden()
{
	return is_picture() && detail::picture.hidden != 0;
}

void flip()
{
	detail::picture.flip();
	std::swap(detail::picture.pixels, detail::picture.hidden);
}

bool is_flipping()
{
	return has_hidden() && detail::picture.is_flipping();
}

PictureSize picture_size()
{
	return {detail::picture.width, detail::picture.height};
}

void clear()
{
	if (!is_picture()) {
		return;	// every cell is drawn anyway
	}
	for (std::uint32_t y = 0; y < detail::picture.height; ++y) {
		for (std::uint32_t x = 0; x < detail::picture.width; ++x) {
			detail::pixels_of_row(y)[x] = 0;
		}
	}
}

void leave_picture()
{
	if (is_picture() && detail::picture.leave != nullptr) {
		detail::picture.leave();
	}
}

} // namespace channels::canvas
