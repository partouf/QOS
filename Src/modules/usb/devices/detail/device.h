// A device on an xHCI controller: where it hangs, its slot and contexts, control
// transfers on endpoint 0 (device.cpp)
#pragma once

#include "devices/devices.h"
#include "rings.h"
#include "standard.h"

#include <cstdint>
#include <optional>
#include <string_view>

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

void log_device(const UsbDevice &device, const std::string_view what);
// The configuration descriptor in its buffer, in hex, 16 bytes a line: for
// a device that nothing here drives
void log_configuration(const UsbDevice &device, const std::uint32_t length);
void wait_milliseconds(const std::uint32_t milliseconds);
volatile std::uint32_t *context(const std::uintptr_t base, const std::uint32_t index, const std::uint32_t size);
volatile std::uint32_t *input_entry(const UsbDevice &device, const std::uint32_t index);
void clear_input(const UsbDevice &device);
void fill_slot(const UsbDevice &device, const std::uint32_t context_entries, const bool is_hub, const std::uint32_t hub_ports,
	const std::uint32_t think_time);
void fill_endpoint(const UsbDevice &device, const std::uint32_t dci, const std::uint32_t type, const std::uint32_t max_packet,
	const std::uint32_t interval, const std::uint32_t dequeue, const std::uint32_t average_length);
std::uint32_t default_max_packet(const std::uint32_t speed);
std::uint32_t interval_of(const std::uint32_t speed, const std::uint8_t interval);
void recover_control(UsbDevice &device);
std::optional<std::uint32_t> control(UsbDevice &device, const standard::Setup &setup);
std::optional<std::uint32_t> get_descriptor(UsbDevice &device, const std::uint8_t request_type, const std::uint8_t type,
	const std::uint32_t length, const std::uint16_t index = 0);
bool request(UsbDevice &device, const std::uint8_t request_type, const std::uint8_t request, const std::uint16_t value,
	const std::uint16_t index);
UsbDevice *address(xhci::Controller &controller, const Position &position, const std::uint32_t speed);
bool read_device_descriptor(UsbDevice &device);
std::uint32_t read_configuration(UsbDevice &device);

// Address the device at position, read what it is and start what it
// offers (devices.cpp; hubs call it for their ports)
void attach(xhci::Controller &controller, const Position &position, std::uint32_t speed);

} // namespace usb::devices::detail
