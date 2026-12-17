#include "display.h"

#include "qos/modules/bochsvga.h"
#include "qos/modules/display.h"
#include "qos/modules/fs.h"
#include "qos/modules/hdaudio.h"
#include "qos/modules/radeon.h"

#include <charconv>
#include <cstdint>
#include <span>
#include <string_view>

namespace startup::display::detail {

using namespace std::literals;

constexpr std::string_view BLANKS = " \t\r";

struct Settings {
	bool is_picture = false;
	bool is_sound_hdmi = false;
	bool is_vsync_on = true;
	std::uint32_t width = 1280;
	std::uint32_t height = 768;
};

// The next word of line, taken off it; empty if there is none
std::string_view take_word(std::string_view &line)
{
	const auto start = line.find_first_not_of(BLANKS);
	if (start == line.npos) {
		return {};
	}
	line.remove_prefix(start);
	const auto word = line.substr(0, line.find_first_of(BLANKS));
	line.remove_prefix(word.size());
	return word;
}

// The number of the next word into value, which stays as it is if it is none
void take_number(std::string_view &line, std::uint32_t &value)
{
	const auto word = take_word(line);
	std::from_chars(word.data(), word.data() + word.size(), value);
}

Settings parsed(std::string_view text)
{
	Settings settings;
	while (!text.empty()) {
		auto line = text.substr(0, text.find('\n'));
		text.remove_prefix(line.size() < text.size() ? line.size() + 1 : line.size());
		line = line.substr(0, line.find('#'));
		const auto name = take_word(line);
		if (name == "terminals"sv) {
			settings.is_picture = take_word(line) == "picture"sv;
		} else if (name == "sound"sv) {
			settings.is_sound_hdmi = take_word(line) == "hdmi"sv;
		} else if (name == "vsync"sv) {
			settings.is_vsync_on = take_word(line) != "off"sv;
		} else if (name == "size"sv) {
			take_number(line, settings.width);
			take_number(line, settings.height);
		}
	}
	return settings;
}

// Sound with the picture, and that output the chosen one; else, as without
// such a card, the jacks stay it
void use_hdmi_sound()
{
	hdaudio::Output output;
	for (std::uint32_t index = 0; hdaudio::output(index, output); ++index) {
		if (output.kind == hdaudio::Kind::HDMI && radeon::sound_on(0) == static_cast<std::uint32_t>(radeon::Result::DONE)) {
			static_cast<void>(hdaudio::choose(index));
			return;
		}
	}
}

} // namespace startup::display::detail

namespace startup::display {

void set_up()
{
	constexpr std::uint32_t MOST = 2048;
	char text[MOST];
	const auto count = fs::read("etc/display.conf", 0, std::span<char>{text, MOST});
	if (count == fs::NO_SIZE) {
		return;
	}
	const auto settings = detail::parsed({text, count});
	::display::set_vsync(settings.is_vsync_on);
	if (settings.is_sound_hdmi) {
		detail::use_hdmi_sound();
	}
	if (!settings.is_picture || radeon::text_on(0) == static_cast<std::uint32_t>(radeon::Result::DONE)) {
		return;
	}
	static_cast<void>(bochsvga::text_on(settings.width, settings.height));	// no such card either: VGA text
}

} // namespace startup::display
