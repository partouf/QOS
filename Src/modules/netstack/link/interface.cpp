// Interfaces and their table (see interface.h)
#include "link/interface.h"
#include "qos/modules/netdev.h"

#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>

namespace netstack::interfaces::detail {

constexpr std::uint32_t ADDRESS_BITS = 32;

std::uint32_t mask_of(const std::uint8_t prefix_length)
{
	return prefix_length == 0 ? 0 : prefix_length >= ADDRESS_BITS ? 0xFFFFFFFF : ~0u << (ADDRESS_BITS - prefix_length);
}

} // namespace netstack::interfaces::detail

namespace netstack {

bool AddressSetting::is_on_network(const ipv4::Address other) const
{
	const auto mask = netstack::interfaces::detail::mask_of(prefix_length);
	return (other.value() & mask) == (address.value() & mask);
}

ipv4::Address AddressSetting::network_broadcast() const
{
	const auto mask = netstack::interfaces::detail::mask_of(prefix_length);
	return ipv4::Address::from_value((address.value() & mask) | ~mask);
}

Interface::Interface(qos::net::NetworkDevice &device, const InterfaceConfig &config) : device_{device}, config_{config}
{
}

void Interface::set_config(const InterfaceConfig &config)
{
	const qos::SpinLock::Hold hold{lock_};
	config_ = config;
	neighbours_ = Neighbours{};
}

bool Interface::send(const std::span<const std::byte> frame)
{
	const bool is_sent = device_.send(frame);
	__atomic_fetch_add(is_sent ? &counts_.sent : &counts_.refused, 1u, __ATOMIC_RELAXED);
	return is_sent;
}

std::uint32_t Interface::receive(const std::span<std::byte> buffer)
{
	const auto size = device_.receive(buffer);
	if (size != 0) {
		__atomic_fetch_add(&counts_.received, 1u, __ATOMIC_RELAXED);
	}
	return size;
}

FrameCounts Interface::frame_counts() const
{
	return {.sent = __atomic_load_n(&counts_.sent, __ATOMIC_RELAXED), .refused = __atomic_load_n(&counts_.refused, __ATOMIC_RELAXED),
		.received = __atomic_load_n(&counts_.received, __ATOMIC_RELAXED)};
}

bool Interface::has_address(const ipv4::Address address) const
{
	const qos::SpinLock::Hold hold{lock_};
	for (std::uint32_t i = 0; i < config_.address_count; ++i) {
		if (config_.addresses[i].address == address) {
			return true;
		}
	}
	return false;
}

bool Interface::is_addressed_to(const ipv4::Address destination) const
{
	if (destination == ipv4::BROADCAST) {
		return true;
	}
	const qos::SpinLock::Hold hold{lock_};
	for (std::uint32_t i = 0; i < config_.address_count; ++i) {
		const auto &setting = config_.addresses[i];
		if (destination == setting.address
			|| (setting.prefix_length < 32 && destination == setting.network_broadcast())) {
			return true;
		}
	}
	return false;
}

bool Interface::is_on_link(const ipv4::Address destination) const
{
	if (destination == ipv4::BROADCAST) {
		return true;
	}
	const qos::SpinLock::Hold hold{lock_};
	for (std::uint32_t i = 0; i < config_.address_count; ++i) {
		if (config_.addresses[i].is_on_network(destination)) {
			return true;
		}
	}
	return false;
}

std::optional<ipv4::Address> Interface::next_hop(const ipv4::Address destination) const
{
	if (is_on_link(destination)) {
		return destination;
	}
	const qos::SpinLock::Hold hold{lock_};
	return config_.gateway;
}

std::optional<ipv4::Address> Interface::source_for(const ipv4::Address next_hop) const
{
	const qos::SpinLock::Hold hold{lock_};
	if (config_.address_count == 0) {
		return std::nullopt;
	}
	for (std::uint32_t i = 0; i < config_.address_count; ++i) {
		if (config_.addresses[i].is_on_network(next_hop)) {
			return config_.addresses[i].address;
		}
	}
	return config_.addresses[0].address;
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

bool Interface::try_begin_draining()
{
	return drain_lock_.try_lock();
}

void Interface::end_draining()
{
	drain_lock_.unlock();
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

Interface *Interfaces::interface_of_held(Entry &entry)
{
	if (entry.interface == nullptr) {
		auto *device = reinterpret_cast<qos::net::NetworkDevice *>(netdev::find(entry.driver_view(), entry.number));
		if (device != nullptr) {
			entry.interface = new Interface{*device, entry.config};
		}
	}
	return entry.interface;
}

void Interfaces::replace(const std::span<NewAddress> addresses)
{
	const qos::SpinLock::Hold hold{lock_};
	for (auto &entry : entries_) {
		entry.config = InterfaceConfig{};
		entry.is_used = entry.interface != nullptr;
	}
	for (auto &address : addresses) {
		address.result = add_held(address);
	}
	for (auto &entry : entries_) {
		if (entry.interface != nullptr) {
			entry.interface->set_config(entry.config);
		}
	}
}

Interfaces::AddResult Interfaces::add_held(const NewAddress &address)
{
	const auto &[driver, number, setting, gateway, result] = address;
	if (driver.empty() || driver.size() > MAX_DRIVER_NAME) {
		return AddResult::BAD_DRIVER;
	}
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
		return AddResult::NO_ROOM;
	}
	auto &config = entry->config;
	if (config.address_count == InterfaceConfig::MAX_ADDRESSES) {
		return AddResult::TOO_MANY_ADDRESSES;
	}
	if (gateway && config.gateway && *config.gateway != *gateway) {
		return AddResult::OTHER_GATEWAY;
	}
	config.addresses[config.address_count++] = setting;
	if (gateway) {
		config.gateway = gateway;
	}
	return AddResult::ADDED;
}

Interface *Interfaces::find(const std::string_view driver, const std::uint32_t number)
{
	const qos::SpinLock::Hold hold{lock_};
	auto *entry = find_held(driver, number);
	return entry == nullptr ? nullptr : interface_of_held(*entry);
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

Interfaces::Present Interfaces::present()
{
	Present result;
	const qos::SpinLock::Hold hold{lock_};
	for (auto &entry : entries_) {
		if (entry.is_used) {
			if (auto *interface = interface_of_held(entry)) {
				result.interfaces[result.count++] = interface;
			}
		}
	}
	return result;
}

Interface *Interfaces::owner_of(const ipv4::Address address)
{
	for (auto *interface : present().interfaces) {
		if (interface != nullptr && interface->has_address(address)) {
			return interface;
		}
	}
	return nullptr;
}

} // namespace netstack
