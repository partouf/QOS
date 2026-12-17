#include "display.h"
#include "display_settings.h"

#include "qos/config_file.h"
#include "qos/modules/bochsvga.h"
#include "qos/modules/display.h"
#include "qos/modules/hdaudio.h"
#include "qos/modules/radeon.h"

#include <cstdint>
#include <string_view>

namespace startup::display::detail {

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
	constexpr std::string_view PATH = "etc/display.conf";
	const auto text = qos::config::load(PATH);
	if (!text) {
		return;
	}
	qos::config::Reader file{*text};
	const auto settings = read_settings(file);
	qos::config::print_problems(PATH, file.problems());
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
