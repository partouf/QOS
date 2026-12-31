// The ring 0 module usb (interface qos/modules/usb.h): its controllers are
// controller.cpp's, the devices on them devices.cpp's, boot keyboards
// keyboards.cpp's, their special keys special_keys.cpp's. This file holds the exports, init and the tick.
#include "controller.h"
#include "devices/claims.h"
#include "devices/devices.h"
#include "devices/lights.h"
#include "ehci.h"
#include "keyboards.h"
#include "special_keys.h"
#include "xhci_registers.h"

#include "qos/abi/hardware.h"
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
std::uint32_t ehci_count;

constexpr qos::hardware::Line XHCI = qos::hardware::pci_class("USB (xHCI)", xhci::PCI_CLASS, xhci::PCI_SUBCLASS, xhci::PCI_INTERFACE);
constexpr qos::hardware::Line EHCI = qos::hardware::pci_class("USB 2 (EHCI), disks only", xhci::PCI_CLASS, xhci::PCI_SUBCLASS,
	ehci::PCI_INTERFACE);
QOS_HARDWARE(DRIVEN) = {XHCI, EHCI};

void transfer_done(xhci::Controller &controller, const xhci::Trb &event)
{
	keyboards::transfer_done(controller, event);	// each only looks at its own
	special_keys::transfer_done(controller, event);
	devices::transfer_done(controller, event);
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

// The EHCI controllers and the disks on them; numbers from first on
std::uint32_t start_ehci(const std::uint32_t first)
{
	constexpr std::uint32_t MOST = 4;
	ehci::Controller *started[MOST];
	std::uint32_t count = 0;
	pci::Device device;
	for (std::uint32_t index = 0; pci::device(index, device) && count < MOST; ++index) {
		if (!qos::hardware::is_pci_device(EHCI, device)) {
			continue;
		}
		auto *const controller = new ehci::Controller;
		if (controller->start(index, device, static_cast<std::uint8_t>(first + count))) {
			started[count++] = controller;	// for good
		} else {
			delete controller;
		}
	}
	const auto start = uptime::milliseconds();
	while (count != 0 && uptime::milliseconds() - start < ehci::Controller::SETTLE) {
		asm volatile("pause");
	}
	for (std::uint32_t i = 0; i < count; ++i) {
		started[i]->attach_ports();
	}
	return count;
}

std::uint32_t init(const qos::module_api::Environment &)
{
	pci::Device device;
	for (std::uint32_t index = 0; pci::device(index, device) && controller_count < MAX_CONTROLLERS; ++index) {
		if (!qos::hardware::is_pci_device(XHCI, device)) {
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
	ehci_count = start_ehci(controller_count);
	if (controller_count + ehci_count == 0) {
		return 0;	// none is fine too
	}
	if (controller_count != 0 && !uptime::every_tick(&tick, 0)) {
		debug::print("usb: no tick for polling: keyboards stay silent\n");
	}
	if (keyboards::count() != 0 && !uptime::in_background(&devices::lights::follow, 0)) {
		debug::print("usb: no place in the background: keyboards without lights\n");
	}
	qos::TextLine line;
	debug::print(line.add("usb: ").add_number(controller_count).add(" xHCI, ").add_number(ehci_count).add(" EHCI, ").add_number(devices::count())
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
	return detail::controller_count + detail::ehci_count;
}

usb::Claimed usb::claim(const std::uint16_t vendor, const std::uint16_t product)
{
	return devices::claim(vendor, product);
}

bool usb::control_out(const Claimed device, const std::uint8_t request_type, const std::uint8_t request, const std::uint16_t value,
	const std::uint16_t index, const std::span<const std::byte> data)
{
	return devices::control_out(device, request_type, request, value, index, data);
}

bool usb::bulk_out(const Claimed device, const std::uint8_t endpoint, const std::span<const std::byte> data)
{
	return devices::bulk_out(device, endpoint, data);
}

bool usb::listen(const Claimed device, const std::uint8_t endpoint, const std::uintptr_t handler, const std::uintptr_t argument)
{
	return devices::listen(device, endpoint, reinterpret_cast<ReportHandler>(handler), argument);
}

namespace usb::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t, std::span<char>)>(usb::device)>("device"),
	qos::module_api::export_function<usb::count>("count"),
	qos::module_api::export_function<usb::controllers>("controllers"),
	qos::module_api::export_function<usb::claim>("claim", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<usb::control_out>("control_out", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<usb::bulk_out>("bulk_out", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<bool (*)(usb::Claimed, std::uint8_t, std::uintptr_t, std::uintptr_t)>(usb::listen)>("listen",
		qos::module_api::MODULES_ONLY),
};

} // namespace usb::detail

QOS_MODULE("usb", usb::detail::EXPORTS, usb::detail::init);
