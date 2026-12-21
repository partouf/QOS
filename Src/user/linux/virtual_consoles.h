// Linux's virtual consoles, as a program that takes the screen asks about
// them (links2 -g, fbterm): the VT_ ioctls on its terminal. QOS's terminals
// keep a program's picture and show it again when switched back to, so
// nothing needs releasing or acquiring: a VT_PROCESS mode is kept but never
// signalled.
#pragma once

#include <cstdint>

namespace linux_layer::virtual_consoles {

// Whether request is one of the VT_ ioctls (type 'V')
bool is_request(std::uint32_t request);

// ioctl on a terminal: VT_GETMODE, VT_SETMODE, VT_GETSTATE, VT_RELDISP,
// VT_WAITACTIVE. -ENOTTY for others
std::int32_t control(std::uint32_t request, void *argument);

} // namespace linux_layer::virtual_consoles
