// The ring 0 module netdev: the network devices by driver and number
// (interface: qos/modules/netdev.h). A fixed table of entries; drivers add
// to it while other modules may already look things up (on other
// processors), so it has a lock, held only to search and fill entries. An
// entry is never removed (drivers stay loaded).
#include "qos/spinlock.h"
#include "qos/modules/netdev.h"
#include "qos/abi/module_api.h"

#include <cstdint>
#include <cstring>
#include <string_view>

namespace netdev::detail {

constexpr std::uint32_t CAPACITY = 16;

struct Entry {
	char driver[MAX_DRIVER_NAME];
	std::uint32_t driver_length;
	std::uint32_t number;
	std::uintptr_t device;	// 0: a free entry

	std::string_view driver_view() const { return {driver, driver_length}; }
};

// No member initialisers: zero, in .bss
Entry entries[CAPACITY];
qos::SpinLock lock;

// The entry for driver's number, nullptr if there is none (lock held)
Entry *find_held(const std::string_view driver, const std::uint32_t number)
{
	for (auto &entry : entries) {
		if (entry.device != 0 && entry.number == number && entry.driver_view() == driver) {
			return &entry;
		}
	}
	return nullptr;
}

} // namespace netdev::detail

bool netdev::add(const std::string_view driver, const std::uint32_t number, const std::uintptr_t device)
{
	if (driver.empty() || driver.size() > MAX_DRIVER_NAME || device == 0) {
		return false;
	}
	const qos::SpinLock::Hold hold{detail::lock};
	if (detail::find_held(driver, number) != nullptr) {
		return false;
	}
	for (auto &entry : detail::entries) {
		if (entry.device == 0) {
			memcpy(entry.driver, driver.data(), driver.size());
			entry.driver_length = driver.size();
			entry.number = number;
			entry.device = device;
			return true;
		}
	}
	return false;
}

std::uintptr_t netdev::find(const std::string_view driver, const std::uint32_t number)
{
	const qos::SpinLock::Hold hold{detail::lock};
	const auto *entry = detail::find_held(driver, number);
	return entry == nullptr ? 0 : entry->device;
}

namespace netdev::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<netdev::add>("add", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<netdev::find>("find", qos::module_api::MODULES_ONLY),
};

} // namespace netdev::detail

QOS_MODULE("netdev", netdev::detail::EXPORTS, nullptr);
