// Linux's /dev/dsp (OSS): samples of any rate, 8 or 16 bits, one channel or
// two, written to it and played through QOS's module hdaudio
#pragma once

#include <cstdint>
#include <string_view>

namespace linux_layer::sound {

constexpr std::string_view PATH = "/dev/dsp";

// Before it is opened: 0, or -ENODEV without anything to play on. The
// settings are OSS's first ones: 8000 a second, 8 bits, one channel
std::int32_t start();

// The SNDCTL_DSP_... ones; -EINVAL for others
std::int32_t control(std::uint32_t request, void *argument);

// Waits until all of it is taken. -EBUSY: another program plays
std::int32_t write(const void *samples, std::uint32_t size);

} // namespace linux_layer::sound
