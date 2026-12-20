// jot: lines of text on the G19's LCD (/dev/fb1, the module g19), in the
// screen's font: each argument a line, or without arguments the lines of
// its standard input. Lines longer than the panel is wide go on on the
// next; when there are more than fit, the last ones are shown.
//   jot "first line" "second line"
//   jot -c 00FF00 -s 2 green
// -c RRGGBB: the letters' colour (white otherwise), -b RRGGBB the background's
// (black); -s N: letters N times as large (1 to 5; each dot of the font a
// block of N by N pixels). -d: the lines go to g19d's text mode instead
// (sbin/g19d, the local socket "g19d"), which keeps them and draws them
// itself; colours and size are its own then.
#include "qos/modules/channels.h"
#include "qos/modules/fs.h"
#include "qos/modules/g19.h"
#include "qos/runtime/print.h"
#include "qos/runtime/program.h"
#include "qos/runtime/programs.h"
#include "qos/runtime/stream.h"

#include <charconv>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace jot::detail {

constexpr std::uint32_t LARGEST = 5;
constexpr std::string_view DAEMON = "g19d";	// its local socket
constexpr std::uint32_t REST = 1000;	// microseconds, while its socket is full
constexpr std::uint16_t WHITE = 0xFFFF;
constexpr std::uint16_t BLACK = 0x0000;

struct Font {
	std::uint32_t rows;
	std::vector<std::uint8_t> bits;	// rows bytes a character, 256 of them

	const std::uint8_t *character(const std::uint8_t which) const { return bits.data() + which * rows; }
};

std::optional<Font> read_font()
{
	Font font{0, {}};
	char rows[channels::FONT_MOST_ROWS];
	for (std::uint32_t which = 0; which < 256; ++which) {
		const auto count = channels::font_rows(static_cast<std::uint8_t>(which), rows);
		if (count == 0) {
			return std::nullopt;
		}
		font.rows = count;
		font.bits.insert(font.bits.end(), rows, rows + count);
	}
	return font;
}

// RRGGBB as RGB565
std::optional<std::uint16_t> colour_of(const std::string_view text)
{
	std::uint32_t value = 0;
	const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value, 16);
	if (text.size() != 6 || error != std::errc{} || end != text.data() + text.size()) {
		return std::nullopt;
	}
	return static_cast<std::uint16_t>((value >> 19 & 0x1F) << 11 | (value >> 10 & 0x3F) << 5 | (value >> 3 & 0x1F));
}

// The lines as the panel shows them: split where they are too long
std::vector<std::string> fitted(const std::vector<std::string> &lines, const std::uint32_t scale)
{
	const std::uint32_t columns = g19::WIDTH / (channels::FONT_WIDTH * scale);
	std::vector<std::string> result;
	for (const auto &line : lines) {
		for (std::size_t at = 0; at == 0 || at < line.size(); at += columns) {
			result.push_back(line.substr(at, columns));
		}
	}
	return result;
}

std::vector<std::string> standard_input_lines()
{
	std::string text;
	char buffer[512];
	while (const auto count = qos::runtime::stream::in().read(buffer)) {
		text.append(buffer, count);
	}
	std::vector<std::string> lines;
	for (std::size_t start = 0; start < text.size();) {
		const auto end = text.find('\n', start);
		const auto stop = end == std::string::npos ? text.size() : end;
		auto line = text.substr(start, stop - start);
		if (!line.empty() && line.back() == '\r') {
			line.pop_back();
		}
		lines.push_back(std::move(line));
		start = stop + 1;
	}
	return lines;
}

std::vector<std::uint16_t> draw(const Font &font, const std::vector<std::string> &lines, const std::uint32_t scale, const std::uint16_t ink,
	const std::uint16_t paper)
{
	std::vector<std::uint16_t> picture(g19::WIDTH * g19::HEIGHT, paper);
	const std::uint32_t letter_width = channels::FONT_WIDTH * scale;
	const std::uint32_t letter_height = font.rows * scale;
	const std::size_t fit = g19::HEIGHT / letter_height;
	const std::size_t first = lines.size() > fit ? lines.size() - fit : 0;
	for (std::size_t row = 0; first + row < lines.size(); ++row) {
		const auto &line = lines[first + row];
		for (std::size_t column = 0; column < line.size(); ++column) {
			const auto *letter = font.character(static_cast<std::uint8_t>(line[column]));
			for (std::uint32_t y = 0; y < letter_height; ++y) {
				auto *pixel = picture.data() + (row * letter_height + y) * g19::WIDTH + column * letter_width;
				for (std::uint32_t x = 0; x < letter_width; ++x) {
					if ((letter[y / scale] & 0x80u >> (x / scale)) != 0) {
						pixel[x] = ink;
					}
				}
			}
		}
	}
	return picture;
}

// lines to g19d's text mode: 0, or 1 if it doesn't listen
int send_to_daemon(const std::vector<std::string> &lines)
{
	sockets::Stream stream;
	if (fs::open_socket(DAEMON, stream) != 0) {
		qos::runtime::println(qos::runtime::stream::err(), "jot: g19d doesn't run (no local socket {})", DAEMON);
		return 1;
	}
	std::string text;
	for (const auto &line : lines) {
		text += line + '\n';
	}
	std::span<const std::byte> left{reinterpret_cast<const std::byte *>(text.data()), text.size()};
	while (!left.empty()) {
		const auto sent = fs::send(stream, left);
		if (sent == fs::NO_SIZE) {
			break;
		}
		if (sent == fs::NOT_YET) {
			qos::runtime::rest(REST);
			continue;
		}
		left = left.subspan(sent);
	}
	fs::close_socket(stream);
	return 0;
}

} // namespace jot::detail

int main()
{
	namespace detail = jot::detail;
	std::uint16_t ink = detail::WHITE;
	std::uint16_t paper = detail::BLACK;
	std::uint32_t scale = 1;
	bool is_to_daemon = false;
	std::vector<std::string> lines;
	const auto arguments = qos::runtime::arguments();
	for (std::uint32_t i = 0; i < arguments.size(); ++i) {
		const std::string_view argument = arguments[i];
		if (argument == "-d") {
			is_to_daemon = true;
		} else if (argument == "-s" && i + 1 < arguments.size()) {
			const auto size = arguments[++i];
			const auto [end, error] = std::from_chars(size.data(), size.data() + size.size(), scale);
			if (error != std::errc{} || end != size.data() + size.size() || scale < 1 || scale > detail::LARGEST) {
				qos::runtime::println(qos::runtime::stream::err(), "jot: a size is 1 to {}: {}", detail::LARGEST, size);
				return 2;
			}
		} else if ((argument == "-c" || argument == "-b") && i + 1 < arguments.size()) {
			const auto colour = detail::colour_of(arguments[++i]);
			if (!colour) {
				qos::runtime::println(qos::runtime::stream::err(), "jot: a colour is RRGGBB in hex: {}", arguments[i]);
				return 2;
			}
			(argument == "-c" ? ink : paper) = *colour;
		} else {
			lines.emplace_back(argument);
		}
	}
	if (lines.empty()) {
		lines = detail::standard_input_lines();
	}
	if (is_to_daemon) {
		return detail::send_to_daemon(lines);
	}
	const auto font = detail::read_font();
	if (!font) {
		qos::runtime::println(qos::runtime::stream::err(), "jot: the screen has no font");
		return 1;
	}
	if (!fs::mount("dev", fs::Layer::DEVICES)) {
		qos::runtime::println(qos::runtime::stream::err(), "jot: no /dev");
		return 1;
	}
	const auto picture = detail::draw(*font, detail::fitted(lines, scale), scale, ink, paper);
	const std::span bytes{reinterpret_cast<const char *>(picture.data()), picture.size() * sizeof(picture[0])};
	if (fs::write("dev/fb1", 0, bytes) != bytes.size()) {
		qos::runtime::println(qos::runtime::stream::err(), "jot: no G19 LCD (/dev/fb1)");
		return 1;
	}
	return 0;
}
