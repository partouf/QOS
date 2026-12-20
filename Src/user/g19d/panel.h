#pragma once

// The G19's LCD as rows of text (namespace g19d::panel): the screen's font
// (channels::font_rows), drawn into a picture of 320x240 RGB565 that goes
// to /dev/fb1 whole.

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace g19d::panel {

struct Line {
	std::string text;
	bool is_marked;	// drawn inverted: a title, the chosen entry
};

class Panel {
public:
	// The font read and dev mounted; none without a font or without the LCD
	static std::optional<Panel> open();

	std::uint32_t columns() const;
	std::uint32_t rows() const;

	// lines from the top, cut to the panel; whether the LCD took the picture
	bool show(std::span<const Line> lines) const;

private:
	std::uint32_t letter_rows_ = 0;
	std::vector<std::uint8_t> font_;	// letter_rows_ bytes a character
};

} // namespace g19d::panel
