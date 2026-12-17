#pragma once

// The devices on the controllers (namespace usb::devices): found on the
// root ports and behind hubs, given a slot and an address, their
// descriptors read; boot keyboards are configured and handed to
// keyboards.cpp, hubs have their ports powered, reset and enumerated.
// Everything here happens when the module starts (devices plugged in later
// are only noted in the log for now).

#include "controller.h"

#include "qos/modules/usb.h"

#include <cstdint>

namespace usb::devices {

// Every device on the controller's root ports, and behind their hubs
void attach_root_ports(xhci::Controller &controller);

// device, which stays for good, among those found
void list(const Device &device);

// The devices found, as usb::Device (any processor)
std::uint32_t count();
bool describe(std::uint32_t index, Device &out);

} // namespace usb::devices
