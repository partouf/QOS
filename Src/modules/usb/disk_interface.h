#pragma once

// Finding a disk in a device's configuration descriptor

#include "standard.h"

#include <cstdint>
#include <optional>
#include <span>

namespace usb {

// The first interface for disks (the mass storage class, bulk-only, SCSI)
// and its two endpoints
struct DiskInterface {
	standard::EndpointDescriptor out;
	standard::EndpointDescriptor in;
	std::uint8_t number;
	std::uint8_t configuration;

	static std::optional<DiskInterface> find(std::span<const std::uint8_t> configuration);
};

} // namespace usb
