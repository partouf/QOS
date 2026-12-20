// Hubs: their ports, reset and status, and the devices below them (hubs.cpp)
#pragma once

#include "devices/detail/device.h"
#include "devices/detail/functions.h"

#include <cstdint>
#include <optional>

namespace usb::devices::detail {

bool hub_port_request(UsbDevice &hub, const std::uint8_t request, const std::uint16_t feature, const std::uint32_t port);
std::optional<std::uint32_t> hub_port_status(UsbDevice &hub, const std::uint32_t port);
std::uint32_t reset_hub_port(UsbDevice &hub, const std::uint32_t port);
Position below(const UsbDevice &hub, const std::uint32_t port, const std::uint32_t speed);
void start_hub(UsbDevice &hub, const Found &found);

} // namespace usb::devices::detail
