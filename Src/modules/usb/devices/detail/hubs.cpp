// Hubs (see hubs.h)
#include "hubs.h"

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

// Hub port requests (11.24.2): to the "other" recipient, wIndex the port
bool hub_port_request(UsbDevice &hub, const std::uint8_t request, const std::uint16_t feature, const std::uint32_t port)
{
	return detail::request(hub, standard::TYPE_CLASS | standard::TO_OTHER, request, feature, static_cast<std::uint16_t>(port));
}

// wPortStatus (low half) and wPortChange (high half); nothing if it failed
std::optional<std::uint32_t> hub_port_status(UsbDevice &hub, const std::uint32_t port)
{
	const auto moved = control(hub, standard::Setup{
		static_cast<std::uint8_t>(standard::DEVICE_TO_HOST | standard::TYPE_CLASS | standard::TO_OTHER),
		standard::GET_STATUS, 0, static_cast<std::uint16_t>(port), 4});
	if (moved.value_or(0) < 4) {
		return std::nullopt;
	}
	std::uint32_t status;
	memcpy(&status, reinterpret_cast<const void *>(hub.buffer), 4);
	return status;
}

// Reset a hub's port with a device on it; the device's speed, 0 if it
// didn't come up
std::uint32_t reset_hub_port(UsbDevice &hub, const std::uint32_t port)
{
	if (!hub_port_request(hub, standard::SET_FEATURE, standard::HUB_PORT_RESET, port)) {
		return 0;
	}
	const auto start = uptime::milliseconds();
	for (;;) {
		wait_milliseconds(RESET_RECOVERY_MILLISECONDS);
		const auto status = hub_port_status(hub, port);
		if (status && (*status >> 16 & standard::HUB_CHANGE_RESET) != 0) {
			hub_port_request(hub, standard::CLEAR_FEATURE, standard::HUB_C_PORT_RESET, port);
			hub_port_request(hub, standard::CLEAR_FEATURE, standard::HUB_C_PORT_CONNECTION, port);
			hub_port_request(hub, standard::CLEAR_FEATURE, standard::HUB_C_PORT_ENABLE, port);
			if ((*status & standard::HUB_PORT_ENABLED) == 0) {
				return 0;
			}
			wait_milliseconds(RESET_RECOVERY_MILLISECONDS);
			return (*status & standard::HUB_PORT_LOW_SPEED) != 0 ? xhci::SPEED_LOW
				: (*status & standard::HUB_PORT_HIGH_SPEED) != 0 ? xhci::SPEED_HIGH
				: xhci::SPEED_FULL;
		}
		if (uptime::milliseconds() - start >= HUB_PORT_RESET_MILLISECONDS) {
			return 0;
		}
	}
}

// Where a device on port of hub hangs
Position below(const UsbDevice &hub, const std::uint32_t port, const std::uint32_t speed)
{
	const auto &up = hub.position;
	Position position{up.root_port, up.route | port << (4 * up.depth), up.depth + 1, port, 0, 0, false};
	if (speed == xhci::SPEED_LOW || speed == xhci::SPEED_FULL) {
		if (hub.speed == xhci::SPEED_HIGH) {
			position.tt_slot = hub.slot;
			position.tt_port = port;
			position.multi_tt = false;	// interface 0, alternate 0: one TT for the hub
		} else {
			position.tt_slot = up.tt_slot;
			position.tt_port = up.tt_port;
			position.multi_tt = up.multi_tt;
		}
	}
	return position;
}

// A USB 2 hub: configured, its ports powered, every device on them attached
void start_hub(UsbDevice &hub, const Found &found)
{
	if (hub.speed == xhci::SPEED_SUPER) {
		log_device(hub, "a USB 3 hub: not yet");
		return;
	}
	if (hub.position.depth >= MAX_DEPTH) {
		log_device(hub, "a hub too deep");
		return;
	}
	const auto length = get_descriptor(hub, standard::TYPE_CLASS, standard::DESCRIPTOR_HUB, 9).value_or(0);
	if (length < 7) {
		log_device(hub, "no hub descriptor");
		return;
	}
	standard::HubDescriptor descriptor{};
	memcpy(&descriptor, reinterpret_cast<const void *>(hub.buffer), length < sizeof(descriptor) ? length : sizeof(descriptor));
	const std::uint32_t ports = descriptor.ports < MAX_HUB_PORTS ? descriptor.ports : MAX_HUB_PORTS;
	const std::uint32_t think_time = hub.speed == xhci::SPEED_HIGH ? (descriptor.characteristics >> 5 & 3) : 0;
	if (!configure(hub, found, {}, true, descriptor.ports, think_time)) {
		return;
	}
	hub.info.flags |= HUB;
	qos::TextLine line;
	log_device(hub, line.add("hub with ").add_number(descriptor.ports).add(" ports").view());
	for (std::uint32_t port = 1; port <= ports; ++port) {
		hub_port_request(hub, standard::SET_FEATURE, standard::HUB_PORT_POWER, port);
	}
	wait_milliseconds(descriptor.power_on_to_good * 2u + CONNECT_DEBOUNCE_MILLISECONDS);
	for (std::uint32_t port = 1; port <= ports; ++port) {
		const auto status = hub_port_status(hub, port);
		if (!status || (*status & standard::HUB_PORT_CONNECTED) == 0) {
			continue;
		}
		const auto speed = reset_hub_port(hub, port);
		if (speed == 0) {
			qos::TextLine failed;
			log_device(hub, failed.add("port ").add_number(port).add(": a device that doesn't come up").view());
			continue;
		}
		attach(*hub.controller, below(hub, port, speed), speed);
	}
}

} // namespace usb::devices::detail
