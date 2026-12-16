#pragma once
// The piece of a card's memory this module uses: SIZE bytes, the last of
// what is visible to the processor. The firmware's screen is at the start
// of the memory, what the firmware keeps for itself at the end of all of it.
#include "cards.h"

#include <cstdint>

namespace radeon::video_memory {

constexpr std::uint32_t SIZE = 1024 * 1024;

// Where the processor sees the piece, mapped the first time; 0 if it can't be
std::uintptr_t piece(const cards::Found &card);

// Where the GPU sees it
std::uint64_t gpu_address(const cards::Found &card);

// What the processor wrote there is there for the GPU when this returns
void flush(const cards::Found &card);

// Write and read back the start of the piece
Result test(const cards::Found &card);

} // namespace radeon::video_memory
