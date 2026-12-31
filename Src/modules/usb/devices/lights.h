#pragma once

// The USB keyboards' lights (namespace usb::devices::lights): as
// keyboard::lights() says, one request to a keyboard for each change.

#include <cstdint>

namespace usb::devices::detail {
struct UsbDevice;
}

namespace usb::devices::lights {

// A keyboard, and the number of its interface
void add(detail::UsbDevice &device, std::uint8_t interface);

// The keyboards that show something else set right. It waits for them: the
// boot processor's loop (uptime::in_background)
void follow(std::uintptr_t);

} // namespace usb::devices::lights
