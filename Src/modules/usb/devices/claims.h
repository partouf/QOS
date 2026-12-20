#pragma once

// Devices that none of usb's own drivers takes, claimed by another module
// (usb::claim, qos/modules/usb.h): their bulk OUT endpoint and control
// requests with data. A claimed device's calls run on the caller's core,
// one at a time (a second rests until the first is done), and rest
// meanwhile.

#include "controller.h"
#include "rings.h"

#include "qos/modules/usb.h"

#include <cstddef>
#include <cstdint>
#include <span>

namespace usb::devices::detail {
struct UsbDevice;
}

namespace usb::devices {

// device, configured but driven by nothing, for claim (from attach)
void keep_unclaimed(detail::UsbDevice &device);

// The first unclaimed device of those ids, its bulk endpoints configured
// and its configuration set; none: Claimed{0}
Claimed claim(std::uint16_t vendor, std::uint16_t product);

// A control request with data to the device (at most CONTROL_MOST bytes)
bool control_out(Claimed claimed, std::uint8_t request_type, std::uint8_t request, std::uint16_t value, std::uint16_t index,
	std::span<const std::byte> data);

// data out on its bulk OUT endpoint, in transfers of BulkDevice::MOST_BYTES
bool bulk_out(Claimed claimed, std::uint8_t endpoint, std::span<const std::byte> data);

// Reports of an interrupt IN endpoint to handler(argument, report), until
// the endpoint fails
bool listen(Claimed claimed, std::uint8_t endpoint, ReportHandler handler, std::uintptr_t argument);

// A transfer event of the controller, if it is a listened endpoint's
// (called with the controller's events lock held)
void transfer_done(xhci::Controller &controller, const xhci::Trb &event);

} // namespace usb::devices
