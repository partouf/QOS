#pragma once
// What HDMI wants to know about the signal, worked out (CEA-861, HDMI 1.3)

#include <array>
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

// "AVI InfoFrame", about the picture, as the registers take it: 13 bytes
// from the second on, the first makes the sum of all of them, with the
// header's, 0
constexpr std::array<std::uint32_t, 4> picture_info(const std::uint8_t number)
{
	constexpr std::uint32_t TYPE = 0x82;
	constexpr std::uint32_t VERSION = 2;
	constexpr std::uint32_t LENGTH = 13;
	constexpr std::uint32_t SHAPE_FOLLOWS = 0x10;	// RGB
	constexpr std::uint32_t WIDE = 0x28;		// 16:9, the picture as well
	constexpr std::uint32_t FULL_RANGE = 0x08;	// 0 is black and 255 white, not 16 and 235
	const std::uint32_t sum = TYPE + VERSION + LENGTH + SHAPE_FOLLOWS + WIDE + FULL_RANGE + number;
	return {((0x100 - (sum & 0xFF)) & 0xFF) | SHAPE_FOLLOWS << 8 | WIDE << 16 | FULL_RANGE << 24, number, 0, VERSION << 24};
}
static_assert(picture_info(19)[0] == 0x0828101C);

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
