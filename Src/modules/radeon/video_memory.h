#pragma once
// The piece of a card's memory this module uses: SIZE bytes, the last of
// what is visible to the processor. The firmware's screen is at the start
// of the memory, what the firmware keeps for itself at the end of all of it.
#include "cards.h"

#include <cstdint>

namespace radeon::video_memory {

constexpr std::uint32_t SIZE = 1024 * 1024;
constexpr std::uint32_t TESTED = 64 * 1024;	// of those, from the start: test()'s
constexpr std::uint32_t ENGINE_END = TESTED + 10 * 4096;	// then copy_engine.cpp's ring, fence and a spare page; the rest is free
// Below the piece, for measuring and for pictures (screen.cpp), one or the other
constexpr std::uint32_t MEASURED = 32 * 1024 * 1024;

// Where the processor sees the piece, mapped the first time; 0 if it can't be
std::uintptr_t piece(const cards::Found &card);

// Where the GPU sees it
std::uint64_t gpu_address(const cards::Found &card);

// bytes of that memory below the piece, from its start, for the processor:
// mapped for good and write-combining (only to be written), so to be asked once; 0 if it can't be
std::uintptr_t map_below(const cards::Found &card, std::uint32_t bytes);

// What the processor wrote there is there for the GPU when this returns
void flush(const cards::Found &card);

// Write and read back the start of the piece
Result test(const cards::Found &card);

} // namespace radeon::video_memory
