#pragma once
// The copper PHY and the MAC's mode (link.cpp): autonegotiation started
// once, then the link read from the PHY (by the background work) and the
// MAC set to the speed and duplex it found. No flow control (no pause
// frames advertised), no forced speeds.

#include "chip.h"

#include <cstdint>
#include <optional>
#include <string_view>

namespace bce::link {

struct State {
	bool is_up;
	std::uint32_t megabits;	// 10, 100 or 1000; 0 when down
	bool is_full_duplex;

	friend constexpr bool operator==(const State &, const State &) = default;
};

// The PHY's identifier (registers 2 and 3); nullopt if it doesn't answer
std::optional<std::uint32_t> identify(chip::Chip &chip);

// Advertise 10, 100 and 1000 Mb/s, half and full duplex, and restart
// autonegotiation; false if the PHY didn't take it
bool negotiate(chip::Chip &chip);

// The link as the PHY sees it now; nullopt if MDIO was busy or the PHY
// didn't answer (for the background work: it doesn't wait)
std::optional<State> read(chip::Chip &chip);

// The MAC set for state (when up)
void apply(const chip::Chip &chip, const State &state);

} // namespace bce::link
