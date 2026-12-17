#pragma once
// The card: switched between VGA text and a picture, through its "dispi"
// registers (an index and a data port)

#include <cstdint>

namespace bochsvga::card {

// Look for it; false if it isn't there
bool find();

struct Shown {
	std::uintptr_t pixels;	// 0: it can't
	std::uintptr_t hidden;	// a second picture, for flip; 0: no memory for it
	std::uint32_t pitch;
};
// A picture of that size shown, with whatever is in it
Shown show(std::uint32_t width, std::uint32_t height);

// The hidden picture shown, the other hidden: at once, this card has no
// frames to wait for. Only port writes.
void flip();

// VGA text again, as it was: only port writes, so also for a halting QKernel
void show_text();

bool is_found();

} // namespace bochsvga::card
