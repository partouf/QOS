#pragma once
// The cards this module drives, found once when it starts
#include "registers.h"

#include "qos/modules/radeon.h"

#include <cstdint>

namespace radeon::cards {

constexpr std::uint32_t MOST = 2;

struct Found {
	Card card;
	std::uint32_t memory_bar;	// physical: where the visible memory starts for the processor
	registers::Registers registers;
};

// Look for them and read what they are; changes nothing on them
void find_all();

// nullptr past the last
Found *get(std::uint32_t index);

} // namespace radeon::cards
