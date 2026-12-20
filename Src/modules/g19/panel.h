#pragma once

// The G19's LCD as a device (namespace g19::panel): its picture as
// programs see it (row-major RGB565), and a frame as the panel takes it (a
// header, then the pixels column after column), sent on bulk OUT 0x02.

#include "qos/modules/usb.h"

#include <cstdint>
#include <span>

namespace g19::panel {

// The LCD claimed from usb and the memory for its picture; false without it
bool start(usb::Claimed device);

// data into the picture at offset (in bytes), then the picture to the
// panel; how many bytes it took (none past the picture's end)
std::uint32_t write(std::uint32_t offset, std::span<const char> data);

// The backlight, 0 to 100
bool set_brightness(std::uint32_t level);

} // namespace g19::panel
