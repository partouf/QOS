#pragma once
// What HDMI wants to know about the signal, worked out (CEA-861, HDMI 1.3)

#include <cstdint>

namespace radeon::hdmi_packets {

// A signal as television sets know it
struct Signal {
	std::uint32_t columns;	// with what isn't shown
	std::uint32_t rows;
	std::uint32_t clock;	// pixels in a millisecond
	std::uint8_t number;	// its video identification code
};
constexpr Signal SIGNALS[] = {
	{1980, 750, 74250, 19},		// 1280x720, 50 Hz
	{1650, 750, 74250, 4},		// 60 Hz
	{2640, 1125, 148500, 31},	// 1920x1080, 50 Hz
	{2200, 1125, 148500, 16},	// 60 Hz
	{864, 625, 27000, 18},		// 720x576
	{858, 525, 27000, 3},		// 720x480
};

// The receiver makes the sound's clock from the picture's: in cycles of this
// one there are samples / 128 of that one
struct SoundClock {
	std::uint32_t cycles;
	std::uint32_t samples;
};
constexpr SoundClock at_32000(const std::uint32_t clock) { return {clock, 4096}; }
constexpr SoundClock at_44100(const std::uint32_t clock) { return {clock / 9 * 10, 6272}; }
constexpr SoundClock at_48000(const std::uint32_t clock) { return {clock, 6144}; }
static_assert(at_44100(74250).cycles == 82500);

} // namespace radeon::hdmi_packets
