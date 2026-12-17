#pragma once

// etc/hotkeys.conf (namespace hotkeys::settings): which special key does
// what (Src/hotkeys.conf says how). Pure: only standard headers and the key
// codes (host-tested, tools/tests).

#include "qos/config_reader.h"

#include <cstdint>
#include <vector>

namespace hotkeys::settings {

enum class Action : std::uint8_t {
	VOLUME,		// amount: how much louder, in hdaudio's hundredths
	MUTE,
	KEY,		// amount: a keyboard::key
	TERMINAL,	// amount: which
};

struct Hotkey {
	std::uint32_t key;	// keyboard::special
	Action action;
	std::int32_t amount;

	friend constexpr bool operator==(const Hotkey &, const Hotkey &) = default;
};

// The hotkeys in the file, one for a key: its last line counts
std::vector<Hotkey> read_hotkeys(qos::config::Reader &file);

} // namespace hotkeys::settings
