// The ring 0 module usb (interface qos/modules/usb.h): its controllers are
// controller.cpp's, the devices on them devices.cpp's, boot keyboards
// keyboards.cpp's, their special keys special_keys.cpp's. This file holds the exports, init and the tick.
#include "controller.h"
#include "devices.h"
#include "keyboards.h"
#include "special_keys.h"
#include "xhci_registers.h"

#include "qos/modules/debug.h"
#include "qos/modules/pci.h"
#include "qos/modules/uptime.h"
#include "qos/modules/usb.h"
#include "qos/abi/module_api.h"
#include "qos/text_line.h"

#include <cstdint>
#include <cstring>
#include <span>

namespace usb::detail {

constexpr std::uint32_t MAX_CONTROLLERS = 4;

xhci::Controller *controllers[MAX_CONTROLLERS];
std::uint32_t controller_count;

bool is_xhci(const pci::Device &device)
{
	return device.class_code == xhci::PCI_CLASS && device.subclass == xhci::PCI_SUBCLASS
		&& device.interface == xhci::PCI_INTERFACE;
}

void transfer_done(xhci::Controller &controller, const xhci::Trb &event)
{
	keyboards::transfer_done(controller, event);	// each only looks at its own
	special_keys::transfer_done(controller, event);
}

// Every timer tick: each controller's events (keyboard reports among them),
// the keys that repeat; ports that changed are only logged for now
void tick(std::uintptr_t)
{
	for (std::uint32_t i = 0; i < controller_count; ++i) {
		auto &controller = *controllers[i];
		controller.poll();
		const auto changes = controller.take_port_changes();
		if (changes != 0) {
			qos::TextLine line;
			debug::log(line.add("usb: xhci ").add_number(controller.number()).add(": ports changed ")
				.add_hex(changes).add(" (not handled yet)\n").view());
		}
	}
	keyboards::repeat_keys();
	special_keys::repeat_keys();
}

std::uint32_t init(const qos::module_api::Environment &)
{
	pci::Device device;
	for (std::uint32_t index = 0; pci::device(index, device) && controller_count < MAX_CONTROLLERS; ++index) {
		if (!is_xhci(device)) {
			continue;
		}
		auto *controller = new xhci::Controller{};
		if (!controller->start(index, device, static_cast<std::uint8_t>(controller_count), transfer_done)) {
			delete controller;	// its DMA memory stays: rare
			continue;
		}
		controllers[controller_count++] = controller;
		devices::attach_root_ports(*controller);
	}
	if (controller_count == 0) {
		return 0;	// none is fine too
	}
	if (!uptime::every_tick(reinterpret_cast<std::uintptr_t>(&tick), 0)) {
		debug::print("usb: no tick for polling: keyboards stay silent\n");
	}
	qos::TextLine line;
	debug::print(line.add("usb: ").add_number(controller_count).add(" xHCI, ").add_number(devices::count())
		.add(" devices, ").add_number(keyboards::count()).add(" keyboards\n").view());
	return 0;
}

} // namespace usb::detail

bool usb::device(const std::uint32_t index, const std::span<char> out)
{
	Device device;
	if (out.size() != sizeof(device) || !devices::describe(index, device)) {
		return false;
	}
	memcpy(out.data(), &device, sizeof(device));
	return true;
}

std::uint32_t usb::count()
{
	return devices::count();
}

std::uint32_t usb::controllers()
{
	return detail::controller_count;
}

namespace usb::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t, std::span<char>)>(usb::device)>("device"),
	qos::module_api::export_function<usb::count>("count"),
	qos::module_api::export_function<usb::controllers>("controllers"),
};

} // namespace usb::detail

QOS_MODULE("usb", usb::detail::EXPORTS, usb::detail::init);
