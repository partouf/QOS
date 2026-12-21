// Linux's framebuffers: /dev/fb0, the program's picture of QOS's module
// display (the screen), and /dev/fb1, the G19's LCD (the module g19). Both
// are files to write in fs's device layer; here what a file can't: their
// size and layout by ioctl, and mapping them.
#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

namespace linux_layer::framebuffer {

enum class Screen : std::uint8_t {
	DISPLAY,	// /dev/fb0: 32 bits a pixel, 0x00RRGGBB
	G19,		// /dev/fb1: 320x240, 16 bits a pixel, RGB565
};

// Which one a path is, if any
std::optional<Screen> screen_of(std::string_view path);

// ioctl on it: FBIOGET_VSCREENINFO, FBIOGET_FSCREENINFO; FBIOPUT_VSCREENINFO
// only sets the height of what is drawn in, up to two screens, and
// FBIOPAN_DISPLAY shows the one that begins at a row of it: a program that
// does that (mplayer) draws in the other meanwhile. FBIOBLANK does nothing.
std::int32_t control(Screen screen, std::uint32_t request, void *argument);

// After a whole write to it: what makes it a picture (fb0's display::show;
// the G19 sends one at every write)
void written(Screen screen);

// mmap of it: memory of the program's own, as large as two screens, that it
// draws in. Until FBIOPAN_DISPLAY nobody tells when a picture is done, so what is in it goes to
// the screen at the program's system calls (look), not between them. Mapped
// again (mplayer does), it is the same memory.
std::intptr_t map(Screen screen, std::uintptr_t length);
// One mapping at address fewer: whether another one still is the same memory,
// which must stay then
bool is_kept(std::uintptr_t address);
void forget_all();	// exec

// Whether and how long a system call rests: what the program drew before it
// is complete then
enum class Rest : std::uint8_t {
	NONE,	// it doesn't rest
	SHORT,	// less than LONG_REST, or not at all (a timeout of 0)
	LONG,	// LONG_REST or more, or until something comes
};
constexpr std::int64_t LONG_REST = 15000000;	// nanoseconds

// At every system call: the mapped pictures onto their screens. Before a
// long rest at once; else if the last time is a while ago (less long before
// a short rest, as when the program begins the next picture)
void look(Rest rest);

} // namespace linux_layer::framebuffer
