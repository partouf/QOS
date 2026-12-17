// What a hotkey does (see actions.h)
#include "actions.h"

#include "qos/modules/channels.h"
#include "qos/modules/hdaudio.h"
#include "qos/modules/keyboard.h"

#include <algorithm>
#include <cstdint>

namespace hotkeys::actions {

void carry_out(const settings::Hotkey &hotkey, const bool is_repeat)
{
	if (is_repeat && hotkey.action != settings::Action::VOLUME) {
		return;
	}
	switch (hotkey.action) {
	case settings::Action::VOLUME: {
		const auto volume = static_cast<std::int32_t>(hdaudio::volume()) + hotkey.amount;
		hdaudio::set_volume(static_cast<std::uint32_t>(std::max(volume, 0)));
		if (hotkey.amount > 0) {
			hdaudio::set_muted(false);
		}
		return;
	}
	case settings::Action::MUTE:
		hdaudio::set_muted(!hdaudio::is_muted());
		return;
	case settings::Action::KEY:
		keyboard::key_changed(static_cast<std::uint32_t>(hotkey.amount), false);
		keyboard::key_changed(static_cast<std::uint32_t>(hotkey.amount), true);
		return;
	case settings::Action::TERMINAL:
		static_cast<void>(channels::show(static_cast<channels::Terminal>(hotkey.amount)));
		return;
	}
}

} // namespace hotkeys::actions
