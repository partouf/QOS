// What a device's interfaces become (see functions.h)
#include "functions.h"
#include "devices/lights.h"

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
	lights::add(device, interface);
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
		return (in_ == 0 || make_ready(in_, device_.bulk_rings[1])) && is_out_ready;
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

bool configure_bulk(UsbDevice &device, const standard::EndpointDescriptor &out, const std::optional<standard::EndpointDescriptor> &in,
	const std::uint8_t configuration)
{
	if (!device.bulk_rings[0].start() || (in && !device.bulk_rings[1].start())) {
		log_device(device, "no DMA memory");
		return false;
	}
	constexpr std::uint32_t AVERAGE = 4096;
	const auto out_dci = xhci::dci_of(out.address);
	const auto in_dci = in ? xhci::dci_of(in->address) : 0u;
	clear_input(device);
	input_entry(device, 0)[1] = 1u << 0 | 1u << out_dci | (in ? 1u << in_dci : 0u);
	memcpy(const_cast<std::uint32_t *>(input_entry(device, 1)), reinterpret_cast<const void *>(device.output), 16);
	auto *slot = input_entry(device, 1);
	slot[0] = (slot[0] & ~(0x1Fu << 27)) | std::max(out_dci, in_dci) << 27;
	slot[3] = 0;
	fill_endpoint(device, out_dci, xhci::ENDPOINT_BULK_OUT, out.max_packet & 0x7FF, 0, device.bulk_rings[0].dequeue_pointer(), AVERAGE);
	if (in) {
		fill_endpoint(device, in_dci, xhci::ENDPOINT_BULK_IN, in->max_packet & 0x7FF, 0, device.bulk_rings[1].dequeue_pointer(), AVERAGE);
	}
	const auto configured = device.controller->command(xhci::Trb{device.input_physical, 0, 0,
		xhci::trb_type(xhci::TRB_CONFIGURE_ENDPOINT) | xhci::trb_slot(device.slot)});
	return configured.code == xhci::COMPLETION_SUCCESS && request(device, 0, standard::SET_CONFIGURATION, configuration, 0);
}

bool configure_interrupt_in(UsbDevice &device, const standard::EndpointDescriptor &endpoint, const xhci::ProducerRing &ring)
{
	const auto dci = xhci::dci_of(endpoint.address);
	clear_input(device);
	input_entry(device, 0)[1] = 1u << 0 | 1u << dci;
	memcpy(const_cast<std::uint32_t *>(input_entry(device, 1)), reinterpret_cast<const void *>(device.output), 16);
	auto *slot = input_entry(device, 1);
	const auto last_dci = std::max(slot[0] >> 27, dci);
	slot[0] = (slot[0] & ~(0x1Fu << 27)) | last_dci << 27;
	slot[3] = 0;
	const std::uint32_t max_packet = endpoint.max_packet & 0x7FF;
	fill_endpoint(device, dci, xhci::ENDPOINT_INTERRUPT_IN, max_packet, interval_of(device.speed, endpoint.interval),
		ring.dequeue_pointer(), max_packet);
	const auto configured = device.controller->command(xhci::Trb{device.input_physical, 0, 0,
		xhci::trb_type(xhci::TRB_CONFIGURE_ENDPOINT) | xhci::trb_slot(device.slot)});
	return configured.code == xhci::COMPLETION_SUCCESS;
}

BulkDevice *make_bulk(UsbDevice &device, const std::uint8_t out, const std::uint8_t in, const std::uint32_t max_packet)
{
	return new XhciBulk{device, out, in, max_packet};
}

// A disk's endpoints configured, and it handed to storage.cpp
void start_disk(UsbDevice &device, const DiskInterface &found)
{
	if (!configure_bulk(device, found.out, found.in, found.configuration)) {
		log_device(device, "a disk that can't be configured");
		return;
	}
	if (storage::add(*make_bulk(device, found.out.address, found.in.address, found.in.max_packet & 0x7FF), found.number)) {
		device.info.flags |= DISK;
	}
}

} // namespace usb::devices::detail
