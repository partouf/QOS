#pragma once

// The interface of the module display (Src/modules/display/): a picture of a
// program's own, shown instead of the text of its terminal while that one is
// on the screen. The program writes pixels; the module keeps them and
// brings them to the screen, so it never draws over another terminal, and
// the picture goes when the program ends. Only while the terminals are in a
// picture themselves (channels::use_picture: not with VGA text). Linux
// programs and ported ones find it as /dev/fb0 (fs::add_device), which this
// module adds. Plain C++: it needs nothing from QOS.

#include <cstdint>
#include <span>

namespace display {

// Pixels are 32 bits, 0x00RRGGBB, a row after the other, (0, 0) at the top
// left; every program's picture is as large as the screen.
struct Info {
	std::uint32_t width;
	std::uint32_t height;
};

// display::info(out) -> whether programs can show pictures now; then an Info
// in out (exactly sizeof(Info) bytes). Call the overload below.
[[nodiscard]] bool info(std::span<char> out);

[[nodiscard]] inline bool info(Info &info)
{
	return display::info(std::span<char>{reinterpret_cast<char *>(&info), sizeof(info)});
}

constexpr std::uint32_t FAILED = 0xFFFFFFFF;

// display::write(offset, pixels) -> how many bytes of pixels went into the
// calling program's picture, offset bytes from its start (perhaps fewer than
// given: write the rest again; 0 from its end on). The first write makes
// the picture, black, on the terminal of the program's output. FAILED if it
// has no terminal, another program has a picture there, or there is no room.
// It is on the screen a moment later, or after show().
std::uint32_t write(std::uint32_t offset, std::span<const char> pixels);

// display::show(): what the calling program wrote is a whole picture: onto
// the screen with it, now. A program that calls this has its changes shown
// only so, never half of one picture and half of the next.
void show();

} // namespace display
