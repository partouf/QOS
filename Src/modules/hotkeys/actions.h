#pragma once

// What a hotkey does (namespace hotkeys::actions): through the modules that
// can do it

#include "settings.h"

namespace hotkeys::actions {

// is_repeat: the key is held already; only the volume goes on then
void carry_out(const settings::Hotkey &hotkey, bool is_repeat);

} // namespace hotkeys::actions
