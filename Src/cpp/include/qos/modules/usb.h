#pragma once

// The interface of the module usb (Src/modules/usb/usb_module.cpp): USB
// host controllers (xHCI) and the devices on them, found when the module
// starts (Docs/Usb.md). Each controller is taken from the BIOS (its USB
// legacy support, the emulated PS/2 keyboard, ends there), reset and
// polled on every timer tick; the devices on its ports are given an
// address and configured. HID keyboards in boot protocol send their keys
// to the keyboard topic (qos/modules/keyboard.h), as the PS/2 keyboard
// does. Plain C++: it needs nothing from QOS. Listing is open to programs.
//
//   usb::Device device;
//   for (std::uint32_t index = 0; usb::device(index, device); ++index) { ... }

#include <cstddef>
#include <cstdint>
#include <span>

namespace usb {

// Device::speed
enum class Speed : std::uint8_t {
	UNKNOWN = 0,
	FULL = 1,	// 12 Mbit/s
	LOW = 2,	// 1.5 Mbit/s
	HIGH = 3,	// 480 Mbit/s
	SUPER = 4,	// 5 Gbit/s
};

// Device::flags
constexpr std::uint8_t KEYBOARD = 1u << 0;	// a boot keyboard sending keys to the keyboard topic
constexpr std::uint8_t HUB = 1u << 1;		// a hub
constexpr std::uint8_t DISK = 1u << 2;		// a disk, its files a place of fs (fs::add_disk)

struct Device {
	std::uint16_t vendor;
	std::uint16_t product;
	std::uint8_t device_class;	// of the device descriptor (0: per interface)
	std::uint8_t subclass;
	std::uint8_t protocol;
	Speed speed;
	std::uint8_t controller;	// which controller, 0..
	std::uint8_t slot;		// the controller's slot (xHCI), 1..
	std::uint8_t root_port;		// the controller's port it hangs off, 1..
	std::uint8_t hub_port;		// behind a hub: that hub's port, else 0
	std::uint8_t depth;		// hubs between it and the root port
	std::uint8_t flags;		// KEYBOARD, HUB, DISK
	std::uint8_t interfaces;
	std::uint8_t reserved;
};
static_assert(sizeof(Device) == 16);

// usb::device(index, out) -> fills a Device (out exactly sizeof(Device)
// bytes) for the index-th device that was configured; false past the
// last. Call the overload below.
[[nodiscard]] bool device(std::uint32_t index, std::span<char> out);

[[nodiscard]] inline bool device(const std::uint32_t index, Device &device)
{
	return usb::device(index, std::span<char>{reinterpret_cast<char *>(&device), sizeof(device)});
}

// usb::count() -> how many devices were configured
std::uint32_t count();

// usb::controllers() -> how many xHCI and EHCI controllers run
std::uint32_t controllers();

// A device that none of usb's own drivers takes (the G19's LCD), for a
// module that drives it. Claimed{0}: none. A claimed device's calls run on
// the caller's core and rest (uptime::nap) while a transfer goes on; one at
// a time per device: a second call rests until the first is done. Modules
// only. Devices on xHCI controllers.
enum class Claimed : std::uint32_t {};

// usb::claim(vendor, product) -> the first device of those ids that is
// configured but driven by nothing and not claimed yet: its first bulk OUT
// and IN endpoints configured, its configuration set (its interrupt
// endpoints: listen). For good
[[nodiscard]] Claimed claim(std::uint16_t vendor, std::uint16_t product);

// usb::control_out(device, request_type, request, value, index, data) ->
// whether the device took a control request from the host, with data (at
// most CONTROL_MOST bytes; may be empty)
constexpr std::uint32_t CONTROL_MOST = 2048;
[[nodiscard]] bool control_out(Claimed device, std::uint8_t request_type, std::uint8_t request, std::uint16_t value, std::uint16_t index,
	std::span<const std::byte> data);

// usb::bulk_out(device, endpoint, data) -> whether all of data went out on
// the device's bulk OUT endpoint (its address, such as 0x02), waited for:
// copied into DMA memory and sent 64KB at a time
[[nodiscard]] bool bulk_out(Claimed device, std::uint8_t endpoint, std::span<const std::byte> data);

// A claimer's function for reports: handler(argument, report). Called on
// whichever processor takes in the controller's events (its timer tick, or
// one waiting for a transfer), with interrupts off and usb's event lock
// held: short, no waiting, no usb calls; publishing an event is fine.
using ReportHandler = void (*)(std::uintptr_t argument, std::span<const std::byte> report);

// usb::listen(device, endpoint, handler, argument) -> whether every report
// of the device's interrupt IN endpoint (its address, such as 0x81) goes
// to handler from now on, until the endpoint fails (at most 4 a device;
// reports up to 512 bytes). The handler's address as a number: call the
// overload below.
[[nodiscard]] bool listen(Claimed device, std::uint8_t endpoint, std::uintptr_t handler, std::uintptr_t argument);
[[nodiscard]] inline bool listen(const Claimed device, const std::uint8_t endpoint, const ReportHandler handler, const std::uintptr_t argument)
{
	return usb::listen(device, endpoint, reinterpret_cast<std::uintptr_t>(handler), argument);
}

} // namespace usb
