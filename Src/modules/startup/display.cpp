#include "display.h"
#include "display_settings.h"

#include "qos/config_file.h"
#include "qos/modules/display.h"

#include <string_view>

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
		static_cast<void>(::display::use_hdmi_sound());
	}
	if (settings.is_picture) {
		static_cast<void>(::display::show_terminals(settings.width, settings.height));	// no card that can: VGA text
	}
}

} // namespace startup::display
