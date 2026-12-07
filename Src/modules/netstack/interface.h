#pragma once

// An interface: a network device (qos::net::NetworkDevice, found through
// the module netdev) with its IPv4 settings and what it learned about its
// neighbours; and the table of interfaces by driver name and device
// number. The table keeps the settings of a device even before its driver
// registered it with netdev (modules load in any order): the interface is
// made the first time it is asked for and the device is there. Each
// interface locks its own state (settings, neighbours, the identification
// counter); the table locks itself, only to search and fill it.

#include "ipv4.h"
#include "neighbours.h"
#include "qos/net/network_device.h"
#include "qos/spinlock.h"

#include <cstdint>
#include <optional>
#include <string_view>

namespace netstack {

struct InterfaceConfig {
	ipv4::Address address;
	std::uint8_t prefix_length = 0;
	ipv4::Address gateway;	// ipv4::ANY: none
};

class Interface {
public:
	Interface(qos::net::NetworkDevice &device, const InterfaceConfig &config);

	qos::net::NetworkDevice &device() const { return device_; }
	ipv4::Address address() const;

	void set_config(const InterfaceConfig &config);

	// Where a packet to destination goes on this link: destination itself
	// when it is in the prefix (or the broadcast address), else the
	// gateway; nothing without one
	[[nodiscard]] std::optional<ipv4::Address> next_hop(ipv4::Address destination) const;

	// Whether a packet to destination is for this host: the interface's
	// address, the broadcast address or its prefix's broadcast address
	[[nodiscard]] bool is_addressed_to(ipv4::Address destination) const;

	[[nodiscard]] std::optional<qos::net::MacAddress> neighbour(ipv4::Address address);
	void remember(ipv4::Address address, const qos::net::MacAddress &mac);

	// A new identification for a packet sent from here
	std::uint16_t next_identification();

private:
	qos::net::NetworkDevice &device_;
	InterfaceConfig config_;
	Neighbours neighbours_;
	std::uint16_t identification_ = 0;
	mutable qos::SpinLock lock_;	// config_, neighbours_, identification_
};

class Interfaces {
public:
	static constexpr std::uint32_t CAPACITY = 8;
	static constexpr std::uint32_t MAX_DRIVER_NAME = 15;

	// Set (or change) the settings of driver's device number; false if the
	// name is too long or the table is full
	bool configure(std::string_view driver, std::uint32_t number, const InterfaceConfig &config);

	// The interface of driver's device number, nullptr if it has no
	// settings or the device isn't there (yet). Interfaces are never
	// removed, so it stays valid.
	[[nodiscard]] Interface *find(std::string_view driver, std::uint32_t number);

	// The settings of driver's device number; nothing if it has none
	[[nodiscard]] std::optional<InterfaceConfig> settings(std::string_view driver, std::uint32_t number);

private:
	struct Entry {
		char driver[MAX_DRIVER_NAME]{};
		std::uint32_t driver_length = 0;
		std::uint32_t number = 0;
		bool is_used = false;
		InterfaceConfig config;
		Interface *interface = nullptr;	// made once the device is there

		std::string_view driver_view() const { return {driver, driver_length}; }
	};

	Entry *find_held(std::string_view driver, std::uint32_t number);

	Entry entries_[CAPACITY]{};
	qos::SpinLock lock_;
};

} // namespace netstack
