// The devices on the controllers (see devices.h)
#include "devices.h"
#include "bulk.h"
#include "disk_interface.h"
#include "keyboards.h"
#include "special_keys.h"
#include "report_descriptor.h"
#include "standard.h"
#include "storage.h"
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

constexpr std::uint32_t CONTROL_MILLISECONDS = 1000;
constexpr std::uint32_t MAX_DEPTH = 5;	// hubs below a root port (route string: 5 tiers)
constexpr std::uint32_t BUFFER_BYTES = 2048;	// descriptors (start of the buffer page)
constexpr std::uint32_t REPORT_OFFSET = 2048;	// interrupt IN data (second half)
constexpr std::uint32_t REPORT_ROOM = 512;	// of it for each endpoint
constexpr std::uint32_t MOST_ENDPOINTS = 4;	// interrupt IN ones used: a keyboard's and three for special keys
static_assert(REPORT_OFFSET + MOST_ENDPOINTS * REPORT_ROOM <= xhci::RING_BYTES);	// a page
constexpr std::uint32_t HUB_PORT_RESET_MILLISECONDS = 500;
constexpr std::uint32_t RESET_RECOVERY_MILLISECONDS = 10;
constexpr std::uint32_t CONNECT_DEBOUNCE_MILLISECONDS = 100;
constexpr std::uint32_t MAX_HUB_PORTS = 15;	// a route string tier is 4 bits

// Where a device hangs: what its slot context needs
struct Position {
	std::uint32_t root_port;
	std::uint32_t route;	// route string: a hub port per tier
	std::uint32_t depth;	// hubs above it
	std::uint32_t hub_port;	// the port of the hub it is on (0: a root port)
	std::uint32_t tt_slot;	// low and full speed behind a high-speed hub:
	std::uint32_t tt_port;	// that hub's slot and port (its transaction translator)
	bool multi_tt;
};

struct UsbDevice {
	xhci::Controller *controller;
	std::uint32_t slot;
	std::uint32_t speed;
	Position position;
	std::uintptr_t input;	// input context (page)
	std::uint32_t input_physical;
	std::uintptr_t output;	// output device context (page)
	std::uint32_t output_physical;
	std::uintptr_t buffer;	// descriptors and reports (page)
	std::uint32_t buffer_physical;
	xhci::ProducerRing control_ring;
	xhci::ProducerRing bulk_rings[2];	// a disk's: out, in
	xhci::ProducerRing interrupt_rings[MOST_ENDPOINTS];	// the first a keyboard's or a hub's interrupt IN endpoint
	standard::DeviceDescriptor descriptor;
	Device info;
};

std::vector<const Device *> *attached;	// made by the first list(): no global constructors
qos::SpinLock attached_lock;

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
	const std::uint32_t length, const std::uint16_t index = 0)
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

// In the configuration (in the buffer): the first interface of that class
// (and subclass and protocol, unless 0xFF) and its first interrupt IN
// endpoint
struct Found {
	standard::InterfaceDescriptor interface;
	standard::EndpointDescriptor endpoint;
	std::uint8_t configuration;
	std::uint8_t interfaces;
};

std::optional<Found> find_interrupt_in(const UsbDevice &device, const std::uint32_t length, const std::uint8_t interface_class,
	const std::uint8_t subclass, const std::uint8_t protocol)
{
	const auto *bytes = reinterpret_cast<const std::uint8_t *>(device.buffer);
	Found result{};
	result.configuration = bytes[5];
	result.interfaces = bytes[4];
	bool in_match = false;
	bool matched = false;
	for (std::uint32_t at = 0; at + 2 <= length && bytes[at] >= 2 && at + bytes[at] <= length; at += bytes[at]) {
		const auto type = bytes[at + 1];
		if (type == standard::DESCRIPTOR_INTERFACE && bytes[at] >= sizeof(standard::InterfaceDescriptor)) {
			standard::InterfaceDescriptor interface;
			memcpy(&interface, bytes + at, sizeof(interface));
			in_match = interface.alternate == 0 && interface.interface_class == interface_class
				&& (subclass == 0xFF || interface.subclass == subclass) && (protocol == 0xFF || interface.protocol == protocol)
				&& !matched;
			if (in_match) {
				result.interface = interface;
			}
		} else if (type == standard::DESCRIPTOR_ENDPOINT && in_match && bytes[at] >= sizeof(standard::EndpointDescriptor)) {
			standard::EndpointDescriptor endpoint;
			memcpy(&endpoint, bytes + at, sizeof(endpoint));
			if ((endpoint.address & standard::ENDPOINT_IN) != 0 && (endpoint.attributes & 3) == standard::TRANSFER_INTERRUPT) {
				result.endpoint = endpoint;
				matched = true;
				in_match = false;
			}
		}
	}
	return matched ? std::optional<Found>{result} : std::nullopt;
}

// The interfaces next to the boot keyboard's (keyboard) that may have its
// special keys: each HID one with an interrupt IN endpoint
std::vector<Found> find_others(const UsbDevice &device, const std::uint32_t length, const Found &keyboard)
{
	const auto *bytes = reinterpret_cast<const std::uint8_t *>(device.buffer);
	std::vector<Found> others;
	Found now{};
	bool is_wanted = false;
	for (std::uint32_t at = 0; at + 2 <= length && bytes[at] >= 2 && at + bytes[at] <= length; at += bytes[at]) {
		const auto type = bytes[at + 1];
		if (type == standard::DESCRIPTOR_INTERFACE && bytes[at] >= sizeof(standard::InterfaceDescriptor)) {
			memcpy(&now.interface, bytes + at, sizeof(now.interface));
			is_wanted = now.interface.alternate == 0 && now.interface.interface_class == standard::CLASS_HID
				&& now.interface.number != keyboard.interface.number;
		} else if (type == standard::DESCRIPTOR_ENDPOINT && is_wanted && bytes[at] >= sizeof(standard::EndpointDescriptor)) {
			memcpy(&now.endpoint, bytes + at, sizeof(now.endpoint));
			if ((now.endpoint.address & standard::ENDPOINT_IN) != 0
				&& (now.endpoint.attributes & 3) == standard::TRANSFER_INTERRUPT
				&& (now.endpoint.max_packet & 0x7FF) <= REPORT_ROOM && others.size() + 1 < MOST_ENDPOINTS) {
				others.push_back(now);
				is_wanted = false;
			}
		}
	}
	return others;
}

// Configure Endpoint with the interrupt IN endpoint found, and those of
// others (and the slot's hub fields), then SET_CONFIGURATION
bool configure(UsbDevice &device, const Found &found, const std::span<const Found> others, const bool is_hub, const std::uint32_t hub_ports,
	const std::uint32_t think_time)
{
	const auto dci = xhci::dci_of(found.endpoint.address);
	auto last_dci = dci;
	auto added = 1u << 0 | 1u << dci;
	for (const auto &other : others) {
		const auto other_dci = xhci::dci_of(other.endpoint.address);
		last_dci = std::max(last_dci, other_dci);
		added |= 1u << other_dci;
	}
	const auto fill = [&device](const standard::EndpointDescriptor &endpoint, const xhci::ProducerRing &ring) {
		const std::uint32_t max_packet = endpoint.max_packet & 0x7FF;
		fill_endpoint(device, xhci::dci_of(endpoint.address), xhci::ENDPOINT_INTERRUPT_IN, max_packet,
			interval_of(device.speed, endpoint.interval), ring.dequeue_pointer(), max_packet);
	};
	clear_input(device);
	input_entry(device, 0)[1] = added;
	memcpy(const_cast<std::uint32_t *>(input_entry(device, 1)), reinterpret_cast<const void *>(device.output), 16);
	auto *slot = input_entry(device, 1);
	slot[0] = (slot[0] & ~(0x1Fu << 27 | 1u << 26)) | last_dci << 27 | (is_hub ? 1u << 26 : 0);
	if (is_hub) {
		slot[1] = (slot[1] & 0x00FFFFFF) | hub_ports << 24;
		slot[2] = (slot[2] & ~(3u << 16)) | think_time << 16;
	}
	slot[3] = 0;
	fill(found.endpoint, device.interrupt_rings[0]);
	for (std::uint32_t i = 0; i < others.size(); ++i) {
		fill(others[i].endpoint, device.interrupt_rings[1 + i]);
	}
	const auto configured = device.controller->command(xhci::Trb{device.input_physical, 0, 0,
		xhci::trb_type(xhci::TRB_CONFIGURE_ENDPOINT) | xhci::trb_slot(device.slot)});
	if (configured.code != xhci::COMPLETION_SUCCESS) {
		qos::TextLine line;
		log_device(device, line.add("Configure Endpoint failed, completion code ").add_number(configured.code).view());
		return false;
	}
	if (!request(device, 0, standard::SET_CONFIGURATION, found.configuration, 0)) {
		log_device(device, "SET_CONFIGURATION failed");
		return false;
	}
	return true;
}

// Reports asked for from an interface next to the keyboard's, if it has
// special keys; which: its ring and its part of the buffer
void start_special_keys(UsbDevice &device, const Found &found, const std::uint32_t which)
{
	const auto interface = found.interface.number;
	const auto length = get_descriptor(device, standard::TO_INTERFACE, standard::DESCRIPTOR_HID_REPORT, BUFFER_BYTES, interface)
		.value_or(0);
	auto keys = hid::ConsumerKeys::read({reinterpret_cast<const std::uint8_t *>(device.buffer), length});
	if (keys.is_empty()) {
		return;
	}
	constexpr std::uint8_t CLASS_TO_INTERFACE = standard::TYPE_CLASS | standard::TO_INTERFACE;
	if (found.interface.subclass == standard::HID_SUBCLASS_BOOT) {
		request(device, CLASS_TO_INTERFACE, standard::HID_SET_PROTOCOL, standard::HID_REPORT_PROTOCOL, interface);
	}
	request(device, CLASS_TO_INTERFACE, standard::HID_SET_IDLE, 0, interface);	// may stall
	const auto offset = REPORT_OFFSET + which * REPORT_ROOM;
	special_keys::add(*device.controller, device.slot, xhci::dci_of(found.endpoint.address), device.interrupt_rings[which],
		device.buffer + offset, device.buffer_physical + offset, found.endpoint.max_packet & 0x7FF, std::move(keys));
	qos::TextLine line;
	log_device(device, line.add("special keys on interface ").add_number(interface).view());
}

bool start_keyboard(UsbDevice &device, const Found &found, std::vector<Found> others)
{
	for (std::uint32_t i = 0; i < others.size(); ++i) {
		if (!device.interrupt_rings[1 + i].start()) {
			others.resize(i);	// no DMA memory
		}
	}
	if (!configure(device, found, others, false, 0, 0)) {
		if (others.empty()) {
			return false;
		}
		others.clear();	// the keyboard alone, then
		if (!configure(device, found, {}, false, 0, 0)) {
			return false;
		}
	}
	const auto interface = found.interface.number;
	constexpr std::uint8_t CLASS_TO_INTERFACE = standard::TYPE_CLASS | standard::TO_INTERFACE;
	request(device, CLASS_TO_INTERFACE, standard::HID_SET_PROTOCOL, standard::HID_BOOT_PROTOCOL, interface);
	request(device, CLASS_TO_INTERFACE, standard::HID_SET_IDLE, 0, interface);	// a report only on a change; may stall
	const std::uint32_t max_packet = found.endpoint.max_packet & 0x7FF;
	const auto length = max_packet < standard::BOOT_REPORT_BYTES ? standard::BOOT_REPORT_BYTES : max_packet;
	if (!keyboards::add(*device.controller, device.slot, xhci::dci_of(found.endpoint.address), device.interrupt_rings[0],
		device.buffer + REPORT_OFFSET, device.buffer_physical + REPORT_OFFSET, length)) {
		log_device(device, "a keyboard too many");
		return false;
	}
	device.info.flags |= KEYBOARD;
	log_device(device, "boot keyboard");
	for (std::uint32_t i = 0; i < others.size(); ++i) {
		start_special_keys(device, others[i], 1 + i);
	}
	return true;
}

// A disk's two endpoints, for storage.cpp (bulk.h)
class XhciBulk final : public BulkDevice {
public:
	XhciBulk(UsbDevice &device, const std::uint8_t out, const std::uint8_t in, const std::uint32_t max_packet)
		: device_{device}, out_{out}, in_{in}, max_packet_{max_packet}
	{
	}

	Moved send(const std::uint32_t physical, const std::uint32_t bytes, const std::uint32_t milliseconds) override
	{
		return move(out_, device_.bulk_rings[0], physical, bytes, milliseconds);
	}

	Moved receive(const std::uint32_t physical, const std::uint32_t bytes, const std::uint32_t milliseconds) override
	{
		return move(in_, device_.bulk_rings[1], physical, bytes, milliseconds);
	}

	bool recover() override
	{
		const bool is_out_ready = make_ready(out_, device_.bulk_rings[0]);
		return make_ready(in_, device_.bulk_rings[1]) && is_out_ready;
	}

	bool request(const std::uint8_t type, const std::uint8_t request, const std::uint16_t value, const std::uint16_t index) override
	{
		return detail::request(device_, type, request, value, index);
	}

	std::optional<std::uint8_t> ask_byte(const std::uint8_t type, const std::uint8_t request, const std::uint16_t value,
		const std::uint16_t index) override
	{
		if (control(device_, standard::Setup{type, request, value, index, 1}).value_or(0) != 1) {
			return std::nullopt;
		}
		return *reinterpret_cast<const volatile std::uint8_t *>(device_.buffer);
	}

private:
	// One transfer: a TRB per page at most (one may not cross 64KB), an event
	// for the last, or for one that stays short
	Moved move(const std::uint8_t address, xhci::ProducerRing &ring, const std::uint32_t physical, const std::uint32_t bytes,
		const std::uint32_t milliseconds)
	{
		constexpr std::uint32_t PAGE = 4096;
		constexpr std::uint32_t MOST_PIECES = MOST_BYTES / PAGE + 1;
		constexpr std::uint32_t MOST_PACKETS_LEFT = 31;	// what its field holds
		std::uint32_t pieces[MOST_PIECES];	// where their TRBs went
		std::uint32_t ends[MOST_PIECES];	// how many bytes up to and with each
		const auto dci = xhci::dci_of(address);
		xhci::Controller::Waiter waiter{*device_.controller, device_.slot, dci};
		std::uint32_t count = 0;
		for (std::uint32_t done = 0; done < bytes; ++count) {
			const auto piece = std::min(bytes - done, PAGE - (physical + done) % PAGE);
			const auto at = physical + done;
			done += piece;
			const auto packets_left = std::min((bytes - done + max_packet_ - 1) / max_packet_, MOST_PACKETS_LEFT);
			pieces[count] = ring.push(xhci::Trb{at, 0, piece | packets_left << 17,
				xhci::trb_type(xhci::TRB_NORMAL) | xhci::TRB_SHORT_PACKET
					| (done < bytes ? xhci::TRB_CHAIN : xhci::TRB_COMPLETION)});
			ends[count] = done;
		}
		device_.controller->ring_doorbell(device_.slot, dci);
		for (;;) {
			const auto event = waiter.next(milliseconds);
			if (!event) {
				return {Outcome::FAILED, 0};
			}
			const auto *const piece = std::find(pieces, pieces + count, event->parameter_low);
			if (piece == pieces + count) {
				continue;	// of the transfer before
			}
			const auto moved = ends[piece - pieces] - xhci::residual_of(event->status);
			switch (xhci::completion_of(event->status)) {
			case xhci::COMPLETION_SUCCESS:
			case xhci::COMPLETION_SHORT_PACKET:
				return {Outcome::DONE, moved};
			case xhci::COMPLETION_STALL:
				return {Outcome::STALLED, 0};
			default:
				return {Outcome::FAILED, 0};
			}
		}
	}

	// Whatever state it is in: running with nothing to do, halted, or with a
	// transfer that doesn't end. The controller's side and the device's
	bool make_ready(const std::uint8_t address, const xhci::ProducerRing &ring)
	{
		constexpr std::uint8_t ENDPOINT_HALT = 0;
		constexpr std::uint8_t TO_ENDPOINT = 0x02;
		auto &controller = *device_.controller;
		const auto where = xhci::trb_endpoint(xhci::dci_of(address)) | xhci::trb_slot(device_.slot);
		// one of the two applies; the other is refused, which is fine
		controller.command(xhci::Trb{0, 0, 0, xhci::trb_type(xhci::TRB_STOP_ENDPOINT) | where});
		controller.command(xhci::Trb{0, 0, 0, xhci::trb_type(xhci::TRB_RESET_ENDPOINT) | where});
		const auto placed = controller.command(xhci::Trb{ring.dequeue_pointer(), 0, 0, xhci::trb_type(xhci::TRB_SET_DEQUEUE) | where});
		return detail::request(device_, TO_ENDPOINT, standard::CLEAR_FEATURE, ENDPOINT_HALT, address)
			&& placed.code == xhci::COMPLETION_SUCCESS;
	}

	UsbDevice &device_;
	std::uint8_t out_;	// the endpoints' addresses
	std::uint8_t in_;
	std::uint32_t max_packet_;
};

// A disk's endpoints configured, and it handed to storage.cpp
void start_disk(UsbDevice &device, const DiskInterface &found)
{
	if (!device.bulk_rings[0].start() || !device.bulk_rings[1].start()) {
		log_device(device, "no DMA memory");
		return;
	}
	const auto out = xhci::dci_of(found.out.address);
	const auto in = xhci::dci_of(found.in.address);
	const std::uint32_t max_packet = found.in.max_packet & 0x7FF;
	constexpr std::uint32_t AVERAGE = 4096;
	clear_input(device);
	input_entry(device, 0)[1] = 1u << 0 | 1u << out | 1u << in;
	memcpy(const_cast<std::uint32_t *>(input_entry(device, 1)), reinterpret_cast<const void *>(device.output), 16);
	auto *slot = input_entry(device, 1);
	slot[0] = (slot[0] & ~(0x1Fu << 27)) | std::max(out, in) << 27;
	slot[3] = 0;
	fill_endpoint(device, out, xhci::ENDPOINT_BULK_OUT, found.out.max_packet & 0x7FF, 0, device.bulk_rings[0].dequeue_pointer(), AVERAGE);
	fill_endpoint(device, in, xhci::ENDPOINT_BULK_IN, max_packet, 0, device.bulk_rings[1].dequeue_pointer(), AVERAGE);
	const auto configured = device.controller->command(xhci::Trb{device.input_physical, 0, 0,
		xhci::trb_type(xhci::TRB_CONFIGURE_ENDPOINT) | xhci::trb_slot(device.slot)});
	if (configured.code != xhci::COMPLETION_SUCCESS
		|| !request(device, 0, standard::SET_CONFIGURATION, found.configuration, 0)) {
		log_device(device, "a disk that can't be configured");
		return;
	}
	if (storage::add(*new XhciBulk{device, found.out.address, found.in.address, max_packet}, found.number)) {
		device.info.flags |= DISK;
	}
}

void attach(xhci::Controller &controller, const Position &position, std::uint32_t speed);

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
