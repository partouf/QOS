#pragma once
// What programs write, as characters: UTF-8, and the font's own characters
// (code page 437, the VGA's) for the bytes that aren't UTF-8. A valid
// UTF-8 sequence is one character; any other byte from 0x80 on is the
// font's character of that number, as QOS's terminals always showed it (so
// a program that writes CP437 lines still draws them). Rarely a pair of
// CP437 bytes is also valid UTF-8 (0xC4 0xB3, "─│", is U+0133): it shows as
// that character.

#include <cstdint>
#include <optional>

namespace channels::unicode {

// The character a byte of the font shows (0x00 .. 0xFF), in Unicode
char32_t of_glyph(std::uint8_t glyph);

// The glyph of the font that shows character, or the nearest one it has
// (rounded corners as corners, quadrants as blocks, ❯ as >); nothing if
// it has none
std::optional<std::uint8_t> glyph_of(char32_t character);

// Reads UTF-8 a byte at a time; a sequence may end in a later write
class Utf8Reader {
public:
	// What one byte gave: first the bytes that turned out not to be UTF-8
	// (stray: each one is the font's character), then perhaps a character
	struct Step {
		std::uint8_t stray[4];
		std::uint32_t stray_count = 0;
		std::optional<char32_t> character;
	};

	Step feed(std::uint8_t byte);

	// Whether a sequence has begun and not ended
	bool is_pending() const { return count_ != 0; }

private:
	std::uint8_t pending_[4] = {};
	std::uint32_t count_ = 0;	// bytes of the sequence so far
	std::uint32_t length_ = 0;	// bytes it has in all
};

} // namespace channels::unicode
