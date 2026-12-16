// Linux's /dev/fb0: the program's picture of QOS's module display, which is
// also there as a file to write (fs's device fb0). Here what a file can't:
// its size and layout, by ioctl.
#pragma once

#include <cstdint>
#include <string_view>

namespace linux_layer::framebuffer {

constexpr std::string_view PATH = "/dev/fb0";

// ioctl on it: FBIOGET_VSCREENINFO, FBIOGET_FSCREENINFO; FBIOPUT_VSCREENINFO
// and FBIOBLANK change nothing and succeed
std::int32_t control(std::uint32_t request, void *argument);

} // namespace linux_layer::framebuffer
