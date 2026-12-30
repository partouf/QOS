#pragma once

// What a hotkey does (namespace hotkeys::actions): through the modules that
// can do it

#include "settings.h"

#include "qos/modules/hotkeys.h"

namespace hotkeys::actions {

// is_repeat: the key is held already; only the volume goes on then
// What the volume keys work on; without it they do nothing
void set_sound(const Sound &sound);

void carry_out(const settings::Hotkey &hotkey, bool is_repeat);

} // namespace hotkeys::actions
