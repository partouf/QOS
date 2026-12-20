// What a device's interfaces become: a keyboard, its special keys, a disk
// (functions.cpp)
#pragma once

#include "bulk.h"
#include "devices/detail/device.h"
#include "disk_interface.h"
#include "standard.h"

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace usb::devices::detail {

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
	const std::uint8_t subclass, const std::uint8_t protocol);
std::vector<Found> find_others(const UsbDevice &device, const std::uint32_t length, const Found &keyboard);
bool configure(UsbDevice &device, const Found &found, const std::span<const Found> others, const bool is_hub, const std::uint32_t hub_ports,
	const std::uint32_t think_time);
void start_special_keys(UsbDevice &device, const Found &found, const std::uint32_t which);
bool start_keyboard(UsbDevice &device, const Found &found, std::vector<Found> others);
// Configure Endpoint with a bulk OUT endpoint, and a bulk IN one if in is
// given (bulk_rings[0] and [1] started for them), then SET_CONFIGURATION
bool configure_bulk(UsbDevice &device, const standard::EndpointDescriptor &out, const std::optional<standard::EndpointDescriptor> &in,
	std::uint8_t configuration);
// Configure Endpoint adding an interrupt IN endpoint on ring (started),
// the configuration already set
bool configure_interrupt_in(UsbDevice &device, const standard::EndpointDescriptor &endpoint, const xhci::ProducerRing &ring);
// The configured bulk endpoints (in 0: none) as a BulkDevice, for good;
// max_packet that of the endpoint the transfers go out on
BulkDevice *make_bulk(UsbDevice &device, std::uint8_t out, std::uint8_t in, std::uint32_t max_packet);
void start_disk(UsbDevice &device, const DiskInterface &found);

} // namespace usb::devices::detail
