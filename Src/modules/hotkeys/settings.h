#pragma once

// etc/hotkeys.conf (namespace hotkeys::settings): which special key does
// what. Pure: only standard headers and the key codes (host-tested,
// tools/tests).

#include <cstdint>
#include <expected>
#include <optional>
#include <string_view>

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

enum class Error : std::uint8_t {
	UNKNOWN_KEY,
	UNKNOWN_ACTION,
	BAD_AMOUNT,	// not one the action takes, or none
	UNEXPECTED_WORD,
};

// One line, without its end: a hotkey, or nothing if it is blank or a
// comment
[[nodiscard]] std::expected<std::optional<Hotkey>, Error> read_line(std::string_view line);

} // namespace hotkeys::settings
