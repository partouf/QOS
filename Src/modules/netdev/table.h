#pragma once
// The table of network devices (table.cpp): a fixed table of entries;
// drivers add to it while other modules may already look things up (on
// other processors), so it has a lock, held only to search and fill
// entries. An entry is never removed (drivers stay loaded), and entries
// are filled in order, so the index-th entry is the index-th device added.
#include "qos/modules/netdev.h"
#include "qos/net/network_device.h"

#include <cstdint>
#include <optional>
#include <string_view>

namespace netdev::table {

// false if the name is empty or too long, the number is taken, or the table is full
bool add(std::string_view driver, std::uint32_t number, qos::net::NetworkDevice &device);
qos::net::NetworkDevice *find(std::string_view driver, std::uint32_t number);
// The index-th device added, with its MAC address and link now
std::optional<Device> describe(std::uint32_t index);

} // namespace netdev::table
