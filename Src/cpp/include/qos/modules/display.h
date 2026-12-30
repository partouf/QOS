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
// only so, never half of one picture and half of the next. Where the card
// has two pictures the screen changes between two of its frames; show() only waits (resting) if the one before
// isn't on the screen yet, so at most once per frame of the screen.
void show();

// display::set_vsync(is_on): whether show() waits for the screen as above, for
// every program, from the next picture on; on at first (etc/display.conf
// sets it at boot). Off: straight into the picture on the screen, at once
// and as often as a program likes, so parts of two pictures can be seen
// together. display::vsync() -> which it is.
void set_vsync(bool is_on);
[[nodiscard]] bool vsync();

// What the drivers of a machine's cards add, when they start and have found
// one (radeon, bochsvga: pictures; hdaudio: sound), so that who uses them
// needn't import them: a driver whose card isn't there may be left out
// (Docs/HardwareSupport.md). All of it is for modules only.
struct Card {
	// The terminals drawn in a picture, of width x height if it can choose;
	// whether they are
	bool (*show_terminals)(std::uint32_t width, std::uint32_t height);
	// Sound sent along with the picture (HDMI); whether it is. nullptr: it can't
	bool (*send_sound)();
};
struct HdmiSound {
	bool (*is_there)();
	void (*use)();	// what programs play goes there
};
// display::add_card(card), display::add_hdmi_sound(sound): exactly the
// struct's bytes. Call the overloads below.
void add_card(std::span<const char> card);
void add_hdmi_sound(std::span<const char> sound);

inline void add_card(const Card &card)
{
	display::add_card(std::span<const char>{reinterpret_cast<const char *>(&card), sizeof(card)});
}

inline void add_hdmi_sound(const HdmiSound &sound)
{
	display::add_hdmi_sound(std::span<const char>{reinterpret_cast<const char *>(&sound), sizeof(sound)});
}

// display::show_terminals(width, height) -> whether a card draws the
// terminals in a picture now, the first added that can. Without one they
// stay VGA text.
bool show_terminals(std::uint32_t width, std::uint32_t height);
// display::use_hdmi_sound() -> whether sound goes along with the picture now
bool use_hdmi_sound();

// What the last picture shown with show() took, and all of them since the
// module started, in cycles of the time stamp counter
struct Timings {
	std::uint32_t shown;		// how many
	std::uint32_t waited;		// of those, how many had to wait for the one before
	std::uint32_t last_rows;	// the last one: how many rows were copied to the screen
	std::uint32_t last_copy;	// how long that took
	std::uint32_t longest_copy;
	std::uint32_t longest_wait;
};

// display::timings(out) -> fills a Timings (out exactly sizeof(Timings)
// bytes). Call the overload below.
[[nodiscard]] bool timings(std::span<char> out);

[[nodiscard]] inline bool timings(Timings &timings)
{
	return display::timings(std::span<char>{reinterpret_cast<char *>(&timings), sizeof(timings)});
}

} // namespace display
