#pragma once

// The special keys of USB keyboards (namespace usb::special_keys): volume,
// play and the like come on interfaces of their own next to the boot
// keyboard's, in reports as each device describes them
// (report_descriptor.h). What went down or up goes to QKernel's topic for
// them (keyboard::special_changed); one that is held repeats as other keys.

#include "controller.h"
#include "report_descriptor.h"
#include "rings.h"

#include <cstdint>

namespace usb::special_keys {

// As keyboards::add, for an interface whose reports have those keys
void add(xhci::Controller &controller, std::uint32_t slot, std::uint32_t dci, xhci::ProducerRing &ring,
	std::uintptr_t buffer, std::uint32_t buffer_physical, std::uint32_t length, hid::ConsumerKeys keys);

void transfer_done(xhci::Controller &controller, const xhci::Trb &event);
void repeat_keys();

} // namespace usb::special_keys
