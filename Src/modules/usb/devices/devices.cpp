// The devices on the controllers (see devices.h); a device's setup and
// control transfers, what its interfaces become and hubs are in detail/
#include "devices/devices.h"
#include "devices/claims.h"
#include "devices/detail/device.h"
#include "devices/detail/functions.h"
#include "devices/detail/hubs.h"

#include "bulk.h"
#include "disk_interface.h"
#include "keyboards.h"
#include "special_keys.h"
#include "report_descriptor.h"
#include "standard.h"
#include "storage/storage.h"
#include "xhci_registers.h"

#include "qos/spinlock.h"
#include "qos/modules/debug.h"
#include "qos/modules/uptime.h"
#include "qos/text_line.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace usb::devices::detail {

std::vector<const Device *> *attached;	// made by the first list()
qos::SpinLock attached_lock;

void remember(UsbDevice &device, const std::optional<Found> &found)
{
	auto &info = device.info;
	info.vendor = device.descriptor.vendor;
	info.product = device.descriptor.product;
	info.device_class = device.descriptor.device_class;
	info.subclass = device.descriptor.subclass;
	info.protocol = device.descriptor.protocol;
	info.speed = static_cast<Speed>(device.speed);
	info.controller = device.controller->number();
	info.slot = static_cast<std::uint8_t>(device.slot);
	info.root_port = static_cast<std::uint8_t>(device.position.root_port);
	info.hub_port = static_cast<std::uint8_t>(device.position.hub_port);
	info.depth = static_cast<std::uint8_t>(device.position.depth);
	info.interfaces = found ? found->interfaces : 0;
	list(info);
}

// The device at position: addressed, described, and driven if it is a
// keyboard, a disk or a hub
void attach(xhci::Controller &controller, const Position &position, const std::uint32_t speed)
{
	auto *device = address(controller, position, speed);
	if (device == nullptr || !read_device_descriptor(*device)) {
		return;
	}
	const auto length = read_configuration(*device);
	qos::TextLine line;
	line.add("device ").add_hex(static_cast<std::uint32_t>(device->descriptor.vendor) << 16 | device->descriptor.product)
		.add(", class ").add_number(device->descriptor.device_class).add(", speed ").add_number(speed)
		.add(", configuration of ").add_number(length).add(" bytes");
	log_device(*device, line.view());
	std::optional<Found> found;
	if (device->descriptor.device_class == standard::CLASS_HUB) {
		found = find_interrupt_in(*device, length, standard::CLASS_HUB, 0xFF, 0xFF);
		remember(*device, found);
		if (found) {
			start_hub(*device, *found);
		}
		return;
	}
	found = find_interrupt_in(*device, length, standard::CLASS_HID, standard::HID_SUBCLASS_BOOT, standard::HID_PROTOCOL_KEYBOARD);
	const auto disk = found ? std::nullopt : DiskInterface::find({reinterpret_cast<const std::uint8_t *>(device->buffer), length});
	remember(*device, found);
	if (disk) {
		start_disk(*device, *disk);
	} else if (found) {
		start_keyboard(*device, *found, find_others(*device, length, *found));
	} else {
		log_configuration(*device, length);
		keep_unclaimed(*device);
	}
}

} // namespace usb::devices::detail

namespace usb::devices {

void attach_root_ports(xhci::Controller &controller)
{
	for (std::uint32_t port = 1; port <= controller.ports(); ++port) {
		const auto status = controller.port_status(port);
		if ((status & xhci::PORT_CONNECTED) == 0) {
			continue;
		}
		// a USB 3 port enables itself; a USB 2 port only through a reset
		const bool enabled = (controller.is_usb3_port(port) && (status & xhci::PORT_ENABLED) != 0) || controller.reset_port(port);
		if (!enabled) {
			qos::TextLine line;
			debug::log(line.add("usb: ").add_number(controller.number()).add(" port ").add_number(port)
				.add(": a device that doesn't come up\n").view());
			continue;
		}
		detail::wait_milliseconds(detail::RESET_RECOVERY_MILLISECONDS);
		const auto speed = xhci::port_speed(controller.port_status(port));
		detail::attach(controller, detail::Position{port, 0, 0, 0, 0, 0, false}, speed);
	}
	controller.take_port_changes();	// those of the resets above
}

void list(const Device &device)
{
	const qos::SpinLock::Hold hold{detail::attached_lock};
	if (detail::attached == nullptr) {
		detail::attached = new std::vector<const Device *>{};
	}
	detail::attached->push_back(&device);
}

std::uint32_t count()
{
	const qos::SpinLock::Hold hold{detail::attached_lock};
	return detail::attached != nullptr ? static_cast<std::uint32_t>(detail::attached->size()) : 0;
}

bool describe(const std::uint32_t index, Device &out)
{
	const qos::SpinLock::Hold hold{detail::attached_lock};
	if (detail::attached == nullptr || index >= detail::attached->size()) {
		return false;
	}
	out = *(*detail::attached)[index];
	return true;
}

} // namespace usb::devices
