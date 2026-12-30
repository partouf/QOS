// What a hotkey does (see actions.h)
#include "actions.h"

#include "qos/modules/channels.h"
#include "qos/modules/hotkeys.h"
#include "qos/modules/keyboard.h"

#include <atomic>
#include <cstdint>

namespace hotkeys::actions::detail {

std::atomic<const Sound *> sound;	// nullptr: none

} // namespace hotkeys::actions::detail

namespace hotkeys::actions {

void set_sound(const Sound &sound)
{
	detail::sound.store(new Sound{sound}, std::memory_order_release);	// once, for good
}

void carry_out(const settings::Hotkey &hotkey, const bool is_repeat)
{
	if (is_repeat && hotkey.action != settings::Action::VOLUME) {
		return;
	}
	const auto *const sound = detail::sound.load(std::memory_order_acquire);
	switch (hotkey.action) {
	case settings::Action::VOLUME:
		if (sound != nullptr) {
			sound->change_volume(hotkey.amount);
		}
		return;
	case settings::Action::MUTE:
		if (sound != nullptr) {
			sound->switch_muted();
		}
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
