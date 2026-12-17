// etc/display.conf (see display_settings.h)
#include "display_settings.h"

#include <cstdint>
#include <string_view>

namespace startup::display {

Settings read_settings(qos::config::Reader &file)
{
	using namespace std::literals;
	constexpr std::uint32_t MOST_PIXELS = 4096;
	Settings settings;
	while (file.next_line()) {
		const auto name = file.word();
		auto changed = settings;
		if (name == "terminals"sv) {
			changed.is_picture = file.one_of<bool>({{"picture"sv, true}, {"text"sv, false}});
		} else if (name == "sound"sv) {
			changed.is_sound_hdmi = file.one_of<bool>({{"hdmi"sv, true}, {"jacks"sv, false}});
		} else if (name == "vsync"sv) {
			changed.is_vsync_on = file.on_or_off();
		} else if (name == "size"sv) {
			changed.width = file.number(1u, MOST_PIXELS);
			changed.height = file.number(1u, MOST_PIXELS);
		} else {
			file.refuse("no such setting"sv);
		}
		if (file.is_line_good()) {
			settings = changed;
		}
	}
	return settings;
}

} // namespace startup::display
