// The sound mode (see sound_mode.h)
#include "sound_mode.h"

#include "qos/modules/hdaudio.h"

#include <algorithm>
#include <string>

namespace g19d::sound {

bool SoundMode::has_changed()
{
	const auto volume = hdaudio::volume();
	const bool is_muted = hdaudio::is_muted();
	const bool is_changed = !is_known_ || volume != volume_ || is_muted != is_muted_;
	volume_ = volume;
	is_muted_ = is_muted;
	is_known_ = true;
	return is_changed;
}

std::vector<panel::Line> SoundMode::lines(const std::uint32_t columns) const
{
	const auto width = columns - 2;
	const auto filled = width * std::min(volume_, hdaudio::FULL_VOLUME) / hdaudio::FULL_VOLUME;
	return {
		{"Sound", true},
		{"", false},
		{"volume " + std::to_string(volume_), false},
		{"[" + std::string(filled, '#') + std::string(width - filled, '.') + "]", false},
		{"mute " + std::string{is_muted_ ? "on" : "off"}, false},
	};
}

} // namespace g19d::sound
