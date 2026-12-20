// The LCD as rows of text (see panel.h)
#include "panel.h"

#include "qos/modules/channels.h"
#include "qos/modules/fs.h"
#include "qos/modules/g19.h"

namespace g19d::panel::detail {

constexpr std::uint16_t INK = 0xFFFF;	// white
constexpr std::uint16_t PAPER = 0x0000;	// black
constexpr std::uint32_t CHARACTERS = 256;
constexpr std::string_view DEVICE = "dev/fb1";

} // namespace g19d::panel::detail

namespace g19d::panel {

std::optional<Panel> Panel::open()
{
	Panel panel;
	char rows[channels::FONT_MOST_ROWS];
	for (std::uint32_t which = 0; which < detail::CHARACTERS; ++which) {
		panel.letter_rows_ = channels::font_rows(static_cast<std::uint8_t>(which), rows);
		if (panel.letter_rows_ == 0) {
			return std::nullopt;
		}
		panel.font_.insert(panel.font_.end(), rows, rows + panel.letter_rows_);
	}
	static_cast<void>(fs::mount("dev", fs::Layer::DEVICES));	// mounted already: fine
	if (!fs::exists(detail::DEVICE)) {
		return std::nullopt;	// no G19 (or no power for its LCD)
	}
	return panel;
}

std::uint32_t Panel::columns() const
{
	return g19::WIDTH / channels::FONT_WIDTH;
}

std::uint32_t Panel::rows() const
{
	return g19::HEIGHT / letter_rows_;
}

bool Panel::show(const std::span<const Line> lines) const
{
	std::vector<std::uint16_t> picture(g19::WIDTH * g19::HEIGHT, detail::PAPER);
	for (std::uint32_t row = 0; row < rows() && row < lines.size(); ++row) {
		const auto &line = lines[row];
		const auto ink = line.is_marked ? detail::PAPER : detail::INK;
		const auto paper = line.is_marked ? detail::INK : detail::PAPER;
		for (std::uint32_t y = 0; y < letter_rows_; ++y) {
			auto *pixels = picture.data() + (row * letter_rows_ + y) * g19::WIDTH;
			for (std::uint32_t column = 0; column < columns(); ++column) {
				const auto character = column < line.text.size() ? static_cast<std::uint8_t>(line.text[column]) : ' ';
				const auto bits = font_[character * letter_rows_ + y];
				for (std::uint32_t x = 0; x < channels::FONT_WIDTH; ++x) {
					pixels[column * channels::FONT_WIDTH + x] = (bits & 0x80u >> x) != 0 ? ink : paper;
				}
			}
		}
	}
	const std::span bytes{reinterpret_cast<const char *>(picture.data()), picture.size() * sizeof(picture[0])};
	return fs::write(detail::DEVICE, 0, bytes) == bytes.size();
}

} // namespace g19d::panel
