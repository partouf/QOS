// Interfaces and their table (see interface.h)
#include "interface.h"
#include "qos/modules/netdev.h"

#include <cstdint>
#include <cstring>
#include <optional>
#include <string_view>

namespace netstack::interfaces::detail {

constexpr std::uint32_t ADDRESS_BITS = 32;

std::uint32_t mask_of(const std::uint8_t prefix_length)
{
	return prefix_length == 0 ? 0 : prefix_length >= ADDRESS_BITS ? 0xFFFFFFFF : ~0u << (ADDRESS_BITS - prefix_length);
}

} // namespace netstack::interfaces::detail

namespace netstack {

Interface::Interface(qos::net::NetworkDevice &device, const InterfaceConfig &config) : device_{device}, config_{config}
{
}

ipv4::Address Interface::address() const
{
	const qos::SpinLock::Hold hold{lock_};
	return config_.address;
}

void Interface::set_config(const InterfaceConfig &config)
{
	const qos::SpinLock::Hold hold{lock_};
	config_ = config;
}

std::optional<ipv4::Address> Interface::next_hop(const ipv4::Address destination) const
{
	namespace detail = netstack::interfaces::detail;
	const qos::SpinLock::Hold hold{lock_};
	const auto mask = detail::mask_of(config_.prefix_length);
	if (destination == ipv4::BROADCAST || (destination.value() & mask) == (config_.address.value() & mask)) {
		return destination;
	}
	if (config_.gateway == ipv4::ANY) {
		return std::nullopt;
	}
	return config_.gateway;
}

bool Interface::is_addressed_to(const ipv4::Address destination) const
{
	namespace detail = netstack::interfaces::detail;
	const qos::SpinLock::Hold hold{lock_};
	const auto mask = detail::mask_of(config_.prefix_length);
	return destination == config_.address || destination == ipv4::BROADCAST
		|| (mask != 0xFFFFFFFF && destination.value() == ((config_.address.value() & mask) | ~mask));
}

std::optional<qos::net::MacAddress> Interface::neighbour(const ipv4::Address address)
{
	const qos::SpinLock::Hold hold{lock_};
	return neighbours_.find(address);
}

void Interface::remember(const ipv4::Address address, const qos::net::MacAddress &mac)
{
	const qos::SpinLock::Hold hold{lock_};
	neighbours_.remember(address, mac);
}

std::uint16_t Interface::next_identification()
{
	const qos::SpinLock::Hold hold{lock_};
	return ++identification_;
}

Interfaces::Entry *Interfaces::find_held(const std::string_view driver, const std::uint32_t number)
{
	for (auto &entry : entries_) {
		if (entry.is_used && entry.number == number && entry.driver_view() == driver) {
			return &entry;
		}
	}
	return nullptr;
}

bool Interfaces::configure(const std::string_view driver, const std::uint32_t number, const InterfaceConfig &config)
{
	if (driver.empty() || driver.size() > MAX_DRIVER_NAME) {
		return false;
	}
	const qos::SpinLock::Hold hold{lock_};
	auto *entry = find_held(driver, number);
	if (entry == nullptr) {
		for (auto &candidate : entries_) {
			if (!candidate.is_used) {
				entry = &candidate;
				memcpy(entry->driver, driver.data(), driver.size());
				entry->driver_length = driver.size();
				entry->number = number;
				entry->is_used = true;
				break;
			}
		}
	}
	if (entry == nullptr) {
		return false;
	}
	entry->config = config;
	if (entry->interface != nullptr) {
		entry->interface->set_config(config);
	}
	return true;
}

Interface *Interfaces::find(const std::string_view driver, const std::uint32_t number)
{
	const qos::SpinLock::Hold hold{lock_};
	auto *entry = find_held(driver, number);
	if (entry == nullptr) {
		return nullptr;
	}
	if (entry->interface == nullptr) {
		auto *device = reinterpret_cast<qos::net::NetworkDevice *>(netdev::find(driver, number));
		if (device != nullptr) {
			entry->interface = new Interface{*device, entry->config};
		}
	}
	return entry->interface;
}

std::optional<InterfaceConfig> Interfaces::settings(const std::string_view driver, const std::uint32_t number)
{
	const qos::SpinLock::Hold hold{lock_};
	const auto *entry = find_held(driver, number);
	if (entry == nullptr) {
		return std::nullopt;
	}
	return entry->config;
}

} // namespace netstack
