#pragma once

// USB keyboards in boot protocol (namespace usb::keyboards): each report
// (8 bytes: modifiers, reserved, up to 6 keys held, as HID usages) is
// compared with the one before; the keys that went down or up go to
// QKernel's keyboard topic (keyboard::key_changed), modifiers first when
// they go down and last when they go up. USB keyboards don't repeat a held
// key: the last key pressed repeats here, after 500 ms, 30 times a second.

#include "controller.h"
#include "rings.h"

#include <cstdint>

namespace usb::keyboards {

// The interrupt IN endpoint dci of slot, configured, with its transfer
// ring and a buffer of length bytes (DMA): reports are asked for from now
// on. False if there is no room for another keyboard.
bool add(xhci::Controller &controller, std::uint32_t slot, std::uint32_t dci, xhci::ProducerRing &ring,
	std::uintptr_t buffer, std::uint32_t buffer_physical, std::uint32_t length);

// A transfer event of an endpoint (Controller's TransferHandler): a report
// if it is one of the keyboards'
void transfer_done(xhci::Controller &controller, const xhci::Trb &event);

// The held key's repeats that are due (the timer tick)
void repeat_keys();

std::uint32_t count();

} // namespace usb::keyboards
