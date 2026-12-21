#pragma once

// The sound mode (namespace g19d::sound): what audioctl shows, the volume
// of everything played and whether it is muted (the module hdaudio). Only
// shown: the keyboard's special keys (hotkeys) and audioctl change them.

#include "panel.h"

#include <cstdint>
#include <vector>

namespace g19d::sound {

class SoundMode {
public:
	// Whether the volume or mute changed since the last call (the
	// keyboard's keys or audioctl change them too)
	bool has_changed();
	std::vector<panel::Line> lines(std::uint32_t columns) const;

private:
	std::uint32_t volume_ = 0;
	bool is_muted_ = false;
	bool is_known_ = false;
};

} // namespace g19d::sound
