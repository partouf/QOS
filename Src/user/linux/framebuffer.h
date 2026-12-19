// Linux's /dev/fb0: the program's picture of QOS's module display, which is
// also there as a file to write (fs's device fb0). Here what a file can't:
// its size and layout, by ioctl.
#pragma once

#include <cstdint>
#include <string_view>

namespace linux_layer::framebuffer {

constexpr std::string_view PATH = "/dev/fb0";

// ioctl on it: FBIOGET_VSCREENINFO, FBIOGET_FSCREENINFO; FBIOPUT_VSCREENINFO
// only sets the height of what is drawn in, up to two screens, and
// FBIOPAN_DISPLAY shows the one that begins at a row of it: a program that
// does that (mplayer) draws in the other meanwhile. FBIOBLANK does nothing.
std::int32_t control(std::uint32_t request, void *argument);

// mmap of it: memory of the program's own, as large as two screens, that it
// draws in. Until FBIOPAN_DISPLAY nobody tells when a picture is done, so what is in it goes to
// the screen at the program's system calls (look), not between them. Mapped
// again (mplayer does), it is the same memory.
std::intptr_t map(std::uintptr_t length);
// One mapping at address fewer: whether another one still is the same memory,
// which must stay then
bool is_kept(std::uintptr_t address);
void forget_all();	// exec

// At every system call: the mapped picture onto the screen, if the last time
// is a while ago; with is_complete, as when the program is about to rest or
// to begin the next picture, sooner
void look(bool is_complete);

} // namespace linux_layer::framebuffer
