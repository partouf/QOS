// A device on an xHCI controller (see device.h)
#include "device.h"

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

void log_device(const UsbDevice &device, const std::string_view what)
{
	qos::TextLine line;
	line.add("usb: ").add_number(device.controller->number()).add(" port ").add_number(device.position.root_port);
	if (device.position.depth != 0) {
		line.add(" route ").add_hex(device.position.route);
	}
	line.add(" slot ").add_number(device.slot).add(": ").add(what).add("\n");
	debug::log(line.view());
}

void log_configuration(const UsbDevice &device, const std::uint32_t length)
{
	constexpr std::string_view DIGITS = "0123456789ABCDEF";
	constexpr std::uint32_t PER_LINE = 16;
	const std::span bytes{reinterpret_cast<const std::uint8_t *>(device.buffer), std::min(length, BUFFER_BYTES)};
	for (std::uint32_t at = 0; at < bytes.size(); at += PER_LINE) {
		qos::TextLine line;
		line.add("configuration +").add_number(at).add(":");
		for (const auto byte : bytes.subspan(at, std::min<std::size_t>(PER_LINE, bytes.size() - at))) {
			const char hex[] = {' ', DIGITS[byte >> 4], DIGITS[byte & 0xF]};
			line.add({hex, sizeof(hex)});
		}
		log_device(device, line.view());
	}
}

void wait_milliseconds(const std::uint32_t milliseconds)
{
	const auto start = uptime::milliseconds();
	while (uptime::milliseconds() - start < milliseconds) {
		asm volatile("pause");
	}
}

volatile std::uint32_t *context(const std::uintptr_t base, const std::uint32_t index, const std::uint32_t size)
{
	return reinterpret_cast<volatile std::uint32_t *>(base + index * size);
}

// Input context entries: 0 the input control context, 1 the slot, 1 + DCI an endpoint
volatile std::uint32_t *input_entry(const UsbDevice &device, const std::uint32_t index)
{
	return context(device.input, index, device.controller->context_size());
}

void clear_input(const UsbDevice &device)
{
	memset(reinterpret_cast<void *>(device.input), 0, xhci::RING_BYTES);
}

// The slot context (6.2.2) for where the device is
void fill_slot(const UsbDevice &device, const std::uint32_t context_entries, const bool is_hub, const std::uint32_t hub_ports,
	const std::uint32_t think_time)
{
	auto *slot = input_entry(device, 1);
	const auto &at = device.position;
	slot[0] = at.route | device.speed << 20 | (at.multi_tt ? 1u << 25 : 0) | (is_hub ? 1u << 26 : 0) | context_entries << 27;
	slot[1] = at.root_port << 16 | hub_ports << 24;
	slot[2] = at.tt_slot | at.tt_port << 8 | think_time << 16;
	slot[3] = 0;
}

// An endpoint context (6.2.3)
void fill_endpoint(const UsbDevice &device, const std::uint32_t dci, const std::uint32_t type, const std::uint32_t max_packet,
	const std::uint32_t interval, const std::uint32_t dequeue, const std::uint32_t average_length)
{
	auto *endpoint = input_entry(device, 1 + dci);
	endpoint[0] = interval << 16;
	endpoint[1] = 3u << 1 | type << 3 | max_packet << 16;	// CErr 3: three tries
	endpoint[2] = dequeue;
	endpoint[3] = 0;
	endpoint[4] = average_length | max_packet << 16;	// max ESIT payload: one packet
}

// Endpoint 0's packet size before the device descriptor says it
std::uint32_t default_max_packet(const std::uint32_t speed)
{
	switch (speed) {
	case xhci::SPEED_SUPER:
		return 512;
	case xhci::SPEED_HIGH:
		return 64;
	default:
		return 8;
	}
}

// The endpoint context's interval (2^interval * 125 us) from bInterval
// (6.2.3.6): frames of 1 ms for low and full speed, 2^(bInterval - 1)
// microframes above
std::uint32_t interval_of(const std::uint32_t speed, const std::uint8_t interval)
{
	if (speed == xhci::SPEED_LOW || speed == xhci::SPEED_FULL) {
		std::uint32_t exponent = 3;
		while (exponent < 10 && (1u << (exponent + 1 - 3)) <= interval) {
			++exponent;
		}
		return exponent;
	}
	return interval == 0 ? 0 : (interval > 16 ? 15u : interval - 1u);
}

// Endpoint 0 halted (a STALL): reset it and go on after what failed
void recover_control(UsbDevice &device)
{
	auto &controller = *device.controller;
	controller.command(xhci::Trb{0, 0, 0,
		xhci::trb_type(xhci::TRB_RESET_ENDPOINT) | xhci::trb_endpoint(xhci::EP0_DCI) | xhci::trb_slot(device.slot)});
	controller.command(xhci::Trb{device.control_ring.dequeue_pointer(), 0, 0,
		xhci::trb_type(xhci::TRB_SET_DEQUEUE) | xhci::trb_endpoint(xhci::EP0_DCI) | xhci::trb_slot(device.slot)});
}

// A control transfer on endpoint 0, its data (if length) in the buffer
// page; the bytes moved, nothing if it failed
std::optional<std::uint32_t> control(UsbDevice &device, const standard::Setup &setup)
{
	const bool in = (setup.request_type & standard::DEVICE_TO_HOST) != 0;
	const std::uint32_t length = setup.length;
	xhci::Controller::Waiter waiter{*device.controller, device.slot, xhci::EP0_DCI};
	std::uint32_t words[2];
	memcpy(words, &setup, sizeof(setup));
	auto &ring = device.control_ring;
	ring.push(xhci::Trb{words[0], words[1], 8,
		xhci::trb_type(xhci::TRB_SETUP) | xhci::TRB_IMMEDIATE
			| (length == 0 ? xhci::TRB_TRANSFER_NONE : in ? xhci::TRB_TRANSFER_IN : xhci::TRB_TRANSFER_OUT)});
	std::uint32_t data = 0;
	if (length != 0) {
		data = ring.push(xhci::Trb{device.buffer_physical, 0, length,
			xhci::trb_type(xhci::TRB_DATA) | xhci::TRB_SHORT_PACKET | (in ? xhci::TRB_IN : 0)});
	}
	const auto status = ring.push(xhci::Trb{0, 0, 0,
		xhci::trb_type(xhci::TRB_STATUS) | xhci::TRB_COMPLETION | (length == 0 || !in ? xhci::TRB_IN : 0)});
	device.controller->ring_doorbell(device.slot, xhci::EP0_DCI);

	std::uint32_t moved = length;
	for (;;) {
		const auto event = waiter.next(CONTROL_MILLISECONDS);
		if (!event) {
			log_device(device, "a control transfer timed out");
			return std::nullopt;
		}
		const auto code = xhci::completion_of(event->status);
		if (code == xhci::COMPLETION_SHORT_PACKET && event->parameter_low == data) {
			moved = length - xhci::residual_of(event->status);
			continue;	// the status stage follows
		}
		if (code == xhci::COMPLETION_SUCCESS && event->parameter_low == status) {
			return moved;
		}
		if (code == xhci::COMPLETION_SUCCESS) {
			continue;
		}
		if (code == xhci::COMPLETION_STALL) {
			recover_control(device);
		}
		return std::nullopt;
	}
}

std::optional<std::uint32_t> get_descriptor(UsbDevice &device, const std::uint8_t request_type, const std::uint8_t type,
	const std::uint32_t length, const std::uint16_t index)
{
	return control(device, standard::Setup{static_cast<std::uint8_t>(standard::DEVICE_TO_HOST | request_type),
		standard::GET_DESCRIPTOR, static_cast<std::uint16_t>(type << 8), index, static_cast<std::uint16_t>(length)});
}

bool request(UsbDevice &device, const std::uint8_t request_type, const std::uint8_t request, const std::uint16_t value,
	const std::uint16_t index)
{
	return control(device, standard::Setup{request_type, request, value, index, 0}).has_value();
}

// A slot, contexts and endpoint 0, and Address Device: the device answers
// at its address from here
UsbDevice *address(xhci::Controller &controller, const Position &position, const std::uint32_t speed)
{
	const auto enabled = controller.command(xhci::Trb{0, 0, 0, xhci::trb_type(xhci::TRB_ENABLE_SLOT)});
	if (enabled.code != xhci::COMPLETION_SUCCESS) {
		debug::log("usb: no slot for a device\n");
		return nullptr;
	}
	auto *device = new UsbDevice{};
	device->controller = &controller;
	device->slot = enabled.slot;
	device->speed = speed;
	device->position = position;
	device->input = xhci::allocate_page(device->input_physical);
	device->output = xhci::allocate_page(device->output_physical);
	device->buffer = xhci::allocate_page(device->buffer_physical);
	if (device->input == 0 || device->output == 0 || device->buffer == 0 || !device->control_ring.start()
		|| !device->interrupt_rings[0].start()) {
		log_device(*device, "no DMA memory");
		return nullptr;	// the pages stay: rare
	}
	controller.set_device_context(device->slot, device->output_physical);

	clear_input(*device);
	input_entry(*device, 0)[1] = 1u << 0 | 1u << 1;	// add: the slot, endpoint 0
	fill_slot(*device, 1, false, 0, 0);
	fill_endpoint(*device, xhci::EP0_DCI, xhci::ENDPOINT_CONTROL, default_max_packet(speed), 0,
		device->control_ring.dequeue_pointer(), 8);
	const auto addressed = controller.command(xhci::Trb{device->input_physical, 0, 0,
		xhci::trb_type(xhci::TRB_ADDRESS_DEVICE) | xhci::trb_slot(device->slot)});
	if (addressed.code != xhci::COMPLETION_SUCCESS) {
		qos::TextLine line;
		log_device(*device, line.add("Address Device failed, completion code ").add_number(addressed.code).view());
		controller.command(xhci::Trb{0, 0, 0, xhci::trb_type(xhci::TRB_DISABLE_SLOT) | xhci::trb_slot(device->slot)});
		controller.set_device_context(device->slot, 0);
		return nullptr;
	}
	return device;
}

// The device descriptor; endpoint 0's packet size corrected (full speed:
// 8 until the descriptor's first 8 bytes say otherwise)
bool read_device_descriptor(UsbDevice &device)
{
	if (get_descriptor(device, 0, standard::DESCRIPTOR_DEVICE, 8).value_or(0) < 8) {
		log_device(device, "no device descriptor");
		return false;
	}
	const auto max_packet = reinterpret_cast<const volatile standard::DeviceDescriptor *>(device.buffer)->max_packet_0;
	if (device.speed == xhci::SPEED_FULL && max_packet != default_max_packet(device.speed) && max_packet != 0) {
		clear_input(device);
		input_entry(device, 0)[1] = 1u << 1;	// endpoint 0
		fill_endpoint(device, xhci::EP0_DCI, xhci::ENDPOINT_CONTROL, max_packet, 0, device.control_ring.dequeue_pointer(), 8);
		device.controller->command(xhci::Trb{device.input_physical, 0, 0,
			xhci::trb_type(xhci::TRB_EVALUATE_CONTEXT) | xhci::trb_slot(device.slot)});
	}
	if (get_descriptor(device, 0, standard::DESCRIPTOR_DEVICE, sizeof(standard::DeviceDescriptor)).value_or(0)
		< sizeof(standard::DeviceDescriptor)) {
		log_device(device, "no full device descriptor");
		return false;
	}
	memcpy(&device.descriptor, reinterpret_cast<const void *>(device.buffer), sizeof(device.descriptor));
	return true;
}

// The first configuration, whole, in the buffer page; its length
std::uint32_t read_configuration(UsbDevice &device)
{
	if (get_descriptor(device, 0, standard::DESCRIPTOR_CONFIGURATION, sizeof(standard::ConfigurationDescriptor)).value_or(0)
		< sizeof(standard::ConfigurationDescriptor)) {
		return 0;
	}
	standard::ConfigurationDescriptor configuration;
	memcpy(&configuration, reinterpret_cast<const void *>(device.buffer), sizeof(configuration));
	const std::uint32_t total = configuration.total_length < BUFFER_BYTES ? configuration.total_length : BUFFER_BYTES;
	return get_descriptor(device, 0, standard::DESCRIPTOR_CONFIGURATION, total).value_or(0);
}

} // namespace usb::devices::detail
