// The table of network devices (table.h)
#include "table.h"

#include "qos/memory.h"
#include "qos/spinlock.h"
#include "qos/modules/netdev.h"
#include "qos/net/network_device.h"

#include <cstdint>
#include <optional>
#include <string_view>

namespace netdev::table::detail {

constexpr std::uint32_t CAPACITY = 16;

struct Entry {
	char driver[MAX_DRIVER_NAME];
	std::uint32_t driver_length;
	std::uint32_t number;
	qos::net::NetworkDevice *device;	// nullptr: a free entry

	std::string_view driver_view() const { return {driver, driver_length}; }
};

// No member initialisers: zero, in .bss
Entry entries[CAPACITY];
qos::SpinLock lock;

// The entry for driver's number, nullptr if there is none (lock held)
Entry *find_held(const std::string_view driver, const std::uint32_t number)
{
	for (auto &entry : entries) {
		if (entry.device != nullptr && entry.number == number && entry.driver_view() == driver) {
			return &entry;
		}
	}
	return nullptr;
}

} // namespace netdev::table::detail

namespace netdev::table {

bool add(const std::string_view driver, const std::uint32_t number, qos::net::NetworkDevice &device)
{
	if (driver.empty() || driver.size() > MAX_DRIVER_NAME) {
		return false;
	}
	const qos::SpinLock::Hold hold{detail::lock};
	if (detail::find_held(driver, number) != nullptr) {
		return false;
	}
	for (auto &entry : detail::entries) {
		if (entry.device == nullptr) {
			memcpy(entry.driver, driver.data(), driver.size());
			entry.driver_length = driver.size();
			entry.number = number;
			entry.device = &device;
			return true;
		}
	}
	return false;
}

qos::net::NetworkDevice *find(const std::string_view driver, const std::uint32_t number)
{
	const qos::SpinLock::Hold hold{detail::lock};
	const auto *entry = detail::find_held(driver, number);
	return entry == nullptr ? nullptr : entry->device;
}

std::optional<Device> describe(const std::uint32_t index)
{
	if (index >= detail::CAPACITY) {
		return std::nullopt;
	}
	detail::Entry entry;
	{
		const qos::SpinLock::Hold hold{detail::lock};
		entry = detail::entries[index];
	}
	if (entry.device == nullptr) {
		return std::nullopt;
	}
	Device result{};	// the device asked outside the lock
	memcpy(result.driver, entry.driver, entry.driver_length);
	result.driver_length = entry.driver_length;
	result.number = entry.number;
	memcpy(result.mac, entry.device->mac_address().bytes, sizeof(result.mac));
	result.is_link_up = entry.device->is_link_up();
	return result;
}

} // namespace netdev::table
