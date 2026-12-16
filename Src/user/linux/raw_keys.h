// The keyboard as Linux's text console gives it to games: key codes, for a
// key that goes down and one that comes up ("medium raw" mode, which a
// program switches on by ioctl on its terminal), from QOS's keyboard events
#pragma once

#include <cstdint>

namespace linux_layer::raw_keys {

// ioctl on a terminal: KDGKBTYPE, KDGKBMODE, KDSKBMODE. -ENOTTY for others
std::int32_t control(std::uint32_t request, void *argument);

// Whether the program reads key codes now: read from its terminal is read()
bool is_on();

// Codes, a byte each (bit 7: the key came up). With none: waits for one, or
// -EAGAIN after set_waiting(false) (O_NONBLOCK)
std::int32_t read(void *into, std::uint32_t size);
void set_waiting(bool waits);

// Back to text, and what was typed meanwhile dropped: else the shell gets it
// as commands. Also before the program ends.
void leave();

} // namespace linux_layer::raw_keys
