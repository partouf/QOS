#pragma once

// The interface of the module bochsvga (Src/modules/bochsvga/): the simple
// graphics card of QEMU (-vga std) and Bochs, PCI 1234:1111, for trying out
// here what other modules do on real cards. Any size, 32 bits a pixel.
// Plain C++: it needs nothing from QOS.

#include <cstdint>

namespace bochsvga {

enum class Result : std::uint32_t {
	DONE = 0,
	NO_CARD = 1,
	NO_MODE = 2,	// not a size it can do
	NO_PICTURE = 3,	// the terminals can't be drawn in it, or are in one already
};

// bochsvga::text_on(width, height) -> a Result: the terminals drawn in a
// picture of that size (pixels) instead of VGA text.
// bochsvga::text_off(): VGA text again. Only for modules and programs of
// clearances 0 to 2.
std::uint32_t text_on(std::uint32_t width, std::uint32_t height);
std::uint32_t text_off();

} // namespace bochsvga
