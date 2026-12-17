#pragma once
// etc/display.conf (Src/display.conf says what is in it). Pure: only standard
// headers (host-tested, tools/tests)

#include "qos/config_reader.h"

#include <cstdint>

namespace startup::display {

struct Settings {
	bool is_picture = false;	// the terminals drawn in a picture
	bool is_sound_hdmi = false;
	bool is_vsync_on = true;
	std::uint32_t width = 1280;
	std::uint32_t height = 768;

	friend constexpr bool operator==(const Settings &, const Settings &) = default;
};

// What a wrong line would set stays as it is above
Settings read_settings(qos::config::Reader &file);

} // namespace startup::display
