// Claimed devices (see claims.h)
#include "devices/claims.h"
#include "devices/detail/device.h"
#include "devices/detail/functions.h"

#include "bulk.h"
#include "standard.h"
#include "xhci_registers.h"

#include "qos/spinlock.h"
#include "qos/modules/debug.h"
#include "qos/modules/memory.h"
#include "qos/modules/uptime.h"
#include "qos/text_line.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <optional>
#include <vector>

namespace usb::devices::detail {

constexpr std::uint32_t TRANSFER_MILLISECONDS = 1000;
constexpr std::uint32_t TURN_REST = 200;	// microseconds, while another call has the device

struct Claim {
	UsbDevice *device;
	BulkDevice *bulk;	// nullptr: it has no bulk OUT endpoint
	std::uint8_t bulk_out;	// that endpoint's address
	std::uintptr_t buffer;	// DMA, BulkDevice::MOST_BYTES
	std::uint32_t buffer_physical;
	std::atomic<bool> is_busy;
	std::uint32_t listened;	// interrupt IN endpoints handed to listen: their rings and report rooms
};

// An interrupt IN endpoint whose reports go to a function of the claimer
struct Listener {
	xhci::Controller *controller;
	std::uint32_t slot;
	std::uint32_t dci;
	xhci::ProducerRing *ring;
	const volatile std::uint8_t *buffer;
	std::uint32_t buffer_physical;
	std::uint32_t length;
	ReportHandler handler;
	std::uintptr_t argument;
};

std::vector<UsbDevice *> *unclaimed;	// made by the first keep_unclaimed
std::vector<Claim *> *claims;
std::vector<Listener> *listeners;
qos::SpinLock claims_lock;	// the three lists

// The configuration (read again into the device's buffer): the first bulk
// OUT and bulk IN endpoints of the interfaces' first settings
struct BulkEndpoints {
	std::optional<standard::EndpointDescriptor> out;
	std::optional<standard::EndpointDescriptor> in;
	std::uint8_t configuration;
};

BulkEndpoints find_bulk(UsbDevice &device)
{
	BulkEndpoints found{};
	const auto length = read_configuration(device);
	const auto *bytes = reinterpret_cast<const std::uint8_t *>(device.buffer);
	if (length < sizeof(standard::ConfigurationDescriptor)) {
		return found;
	}
	found.configuration = bytes[5];
	bool is_first_setting = false;
	for (std::uint32_t at = 0; at + 2 <= length && bytes[at] >= 2 && at + bytes[at] <= length; at += bytes[at]) {
		const auto type = bytes[at + 1];
		if (type == standard::DESCRIPTOR_INTERFACE && bytes[at] >= sizeof(standard::InterfaceDescriptor)) {
			standard::InterfaceDescriptor interface;
			memcpy(&interface, bytes + at, sizeof(interface));
			is_first_setting = interface.alternate == 0;
		} else if (type == standard::DESCRIPTOR_ENDPOINT && is_first_setting && bytes[at] >= sizeof(standard::EndpointDescriptor)) {
			standard::EndpointDescriptor endpoint;
			memcpy(&endpoint, bytes + at, sizeof(endpoint));
			if ((endpoint.attributes & 3) != standard::TRANSFER_BULK) {
				continue;
			}
			auto &slot = (endpoint.address & standard::ENDPOINT_IN) != 0 ? found.in : found.out;
			if (!slot) {
				slot = endpoint;
			}
		}
	}
	return found;
}

// The endpoint of that address in the first settings of the configuration
// (read again into the device's buffer)
std::optional<standard::EndpointDescriptor> find_endpoint(UsbDevice &device, const std::uint8_t address)
{
	const auto length = read_configuration(device);
	const auto *bytes = reinterpret_cast<const std::uint8_t *>(device.buffer);
	bool is_first_setting = false;
	for (std::uint32_t at = 0; at + 2 <= length && bytes[at] >= 2 && at + bytes[at] <= length; at += bytes[at]) {
		const auto type = bytes[at + 1];
		if (type == standard::DESCRIPTOR_INTERFACE && bytes[at] >= sizeof(standard::InterfaceDescriptor)) {
			is_first_setting = bytes[at + 3] == 0;
		} else if (type == standard::DESCRIPTOR_ENDPOINT && is_first_setting && bytes[at] >= sizeof(standard::EndpointDescriptor)
			&& bytes[at + 2] == address) {
			standard::EndpointDescriptor endpoint;
			memcpy(&endpoint, bytes + at, sizeof(endpoint));
			return endpoint;
		}
	}
	return std::nullopt;
}

void ask_for_report(const Listener &listener)
{
	listener.ring->push(xhci::Trb{listener.buffer_physical, 0, listener.length,
		xhci::trb_type(xhci::TRB_NORMAL) | xhci::TRB_COMPLETION | xhci::TRB_SHORT_PACKET});
	listener.controller->ring_doorbell(listener.slot, listener.dci);
}

Claim *claim_of(const Claimed claimed)
{
	const auto number = static_cast<std::uint32_t>(claimed);
	const qos::SpinLock::Hold hold{claims_lock};
	if (claims == nullptr || number == 0 || number > claims->size()) {
		return nullptr;
	}
	return (*claims)[number - 1];
}

// The device for one call at a time: resting while another has it
class Turn {
public:
	explicit Turn(Claim &claim) : claim_{claim}
	{
		while (claim_.is_busy.exchange(true, std::memory_order_acquire)) {
			uptime::nap(TURN_REST);
		}
	}
	~Turn() { claim_.is_busy.store(false, std::memory_order_release); }
	Turn(const Turn &) = delete;
	Turn &operator=(const Turn &) = delete;

private:
	Claim &claim_;
};

} // namespace usb::devices::detail

namespace usb::devices {

void keep_unclaimed(detail::UsbDevice &device)
{
	const qos::SpinLock::Hold hold{detail::claims_lock};
	if (detail::unclaimed == nullptr) {
		detail::unclaimed = new std::vector<detail::UsbDevice *>{};
	}
	detail::unclaimed->push_back(&device);
}

Claimed claim(const std::uint16_t vendor, const std::uint16_t product)
{
	detail::UsbDevice *device = nullptr;
	{
		const qos::SpinLock::Hold hold{detail::claims_lock};
		if (detail::unclaimed == nullptr) {
			return Claimed{0};
		}
		const auto found = std::find_if(detail::unclaimed->begin(), detail::unclaimed->end(), [=](const detail::UsbDevice *each) {
			return each->descriptor.vendor == vendor && each->descriptor.product == product;
		});
		if (found == detail::unclaimed->end()) {
			return Claimed{0};
		}
		device = *found;
		detail::unclaimed->erase(found);
	}
	auto *claim = new detail::Claim{device, nullptr, 0, 0, 0, false, 0};
	const auto endpoints = detail::find_bulk(*device);
	if (endpoints.out) {
		claim->buffer = memory::allocate_dma(BulkDevice::MOST_BYTES);
		const bool is_configured = claim->buffer != 0
			&& detail::configure_bulk(*device, *endpoints.out, endpoints.in, endpoints.configuration);
		if (!is_configured) {
			detail::log_device(*device, "a claimed device that can't be configured");
			delete claim;
			return Claimed{0};
		}
		claim->buffer_physical = memory::physical(claim->buffer);
		claim->bulk_out = endpoints.out->address;
		claim->bulk = detail::make_bulk(*device, endpoints.out->address, endpoints.in ? endpoints.in->address : 0,
			endpoints.out->max_packet & 0x7FF);
	} else if (!detail::request(*device, 0, standard::SET_CONFIGURATION, endpoints.configuration, 0)) {
		detail::log_device(*device, "a claimed device that can't be configured");
		delete claim;
		return Claimed{0};
	}
	const qos::SpinLock::Hold hold{detail::claims_lock};
	if (detail::claims == nullptr) {
		detail::claims = new std::vector<detail::Claim *>{};
	}
	detail::claims->push_back(claim);
	detail::log_device(*device, "claimed");
	return Claimed{static_cast<std::uint32_t>(detail::claims->size())};
}

bool control_out(const Claimed claimed, const std::uint8_t request_type, const std::uint8_t request, const std::uint16_t value,
	const std::uint16_t index, const std::span<const std::byte> data)
{
	auto *claim = detail::claim_of(claimed);
	if (claim == nullptr || data.size() > CONTROL_MOST || (request_type & standard::DEVICE_TO_HOST) != 0) {
		return false;
	}
	const detail::Turn turn{*claim};
	auto &device = *claim->device;
	memcpy(reinterpret_cast<void *>(device.buffer), data.data(), data.size());
	const standard::Setup setup{request_type, request, value, index, static_cast<std::uint16_t>(data.size())};
	const auto moved = detail::control(device, setup);
	return moved && *moved == data.size();
}

bool bulk_out(const Claimed claimed, const std::uint8_t endpoint, const std::span<const std::byte> data)
{
	auto *claim = detail::claim_of(claimed);
	if (claim == nullptr || claim->bulk == nullptr || endpoint != claim->bulk_out) {
		return false;
	}
	const detail::Turn turn{*claim};
	for (std::size_t done = 0; done < data.size();) {
		const auto piece = std::min<std::size_t>(data.size() - done, BulkDevice::MOST_BYTES);
		memcpy(reinterpret_cast<void *>(claim->buffer), data.data() + done, piece);
		const auto moved = claim->bulk->send(claim->buffer_physical, static_cast<std::uint32_t>(piece), detail::TRANSFER_MILLISECONDS);
		if (moved.outcome != BulkDevice::Outcome::DONE || moved.bytes != piece) {
			claim->bulk->recover();
			return false;
		}
		done += piece;
	}
	return true;
}

bool listen(const Claimed claimed, const std::uint8_t endpoint, const ReportHandler handler, const std::uintptr_t argument)
{
	auto *claim = detail::claim_of(claimed);
	if (claim == nullptr || handler == nullptr || (endpoint & standard::ENDPOINT_IN) == 0) {
		return false;
	}
	const detail::Turn turn{*claim};
	auto &device = *claim->device;
	const auto found = detail::find_endpoint(device, endpoint);
	if (!found || (found->attributes & 3) != standard::TRANSFER_INTERRUPT || (found->max_packet & 0x7FF) > detail::REPORT_ROOM
		|| claim->listened == detail::MOST_ENDPOINTS) {
		return false;
	}
	const auto which = claim->listened;
	auto &ring = device.interrupt_rings[which];
	if ((which != 0 && !ring.start()) || !detail::configure_interrupt_in(device, *found, ring)) {	// the first was started with the device
		detail::log_device(device, "an interrupt endpoint that can't be configured");
		return false;
	}
	++claim->listened;
	const auto offset = detail::REPORT_OFFSET + which * detail::REPORT_ROOM;
	const detail::Listener listener{device.controller, device.slot, xhci::dci_of(endpoint), &ring,
		reinterpret_cast<const volatile std::uint8_t *>(device.buffer + offset), device.buffer_physical + offset,
		static_cast<std::uint32_t>(found->max_packet & 0x7FF), handler, argument};
	{
		const qos::SpinLock::Hold hold{detail::claims_lock};
		if (detail::listeners == nullptr) {
			detail::listeners = new std::vector<detail::Listener>{};
		}
		detail::listeners->push_back(listener);
	}
	detail::ask_for_report(listener);
	return true;
}

void transfer_done(xhci::Controller &controller, const xhci::Trb &event)
{
	std::optional<detail::Listener> found;
	{
		const qos::SpinLock::Hold hold{detail::claims_lock};
		if (detail::listeners == nullptr) {
			return;
		}
		const auto listener = std::ranges::find_if(*detail::listeners, [&](const detail::Listener &one) {
			return one.controller == &controller && one.slot == xhci::slot_of(event.control) && one.dci == xhci::endpoint_of(event.control);
		});
		if (listener == detail::listeners->end()) {
			return;
		}
		found = *listener;
	}
	const auto code = xhci::completion_of(event.status);
	if (code != xhci::COMPLETION_SUCCESS && code != xhci::COMPLETION_SHORT_PACKET) {
		qos::TextLine line;
		debug::log(line.add("usb: claimed device in slot ").add_number(found->slot).add(": interrupt transfer failed, completion code ")
			.add_number(code).add("\n").view());
		return;	// a halted endpoint: no more reports asked for
	}
	std::byte report[detail::REPORT_ROOM];
	const auto received = found->length - std::min(found->length, xhci::residual_of(event.status));
	for (std::uint32_t i = 0; i < received; ++i) {
		report[i] = static_cast<std::byte>(found->buffer[i]);
	}
	found->handler(found->argument, std::span<const std::byte>{report, received});
	detail::ask_for_report(*found);
}

} // namespace usb::devices
