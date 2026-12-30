#pragma once

// An interface: a network device (qos::net::NetworkDevice, found through
// the module netdev) with its IPv4 addresses (each with its prefix: the
// network it is on), a gateway for everything else, and what it learned
// about its neighbours; and the table of interfaces by driver name and
// device number. The table keeps the settings of a device even before its
// driver registered it with netdev (modules load in any order): the
// interface is made the first time it is asked for and the device is
// there. Each interface locks its own state (settings, neighbours, the
// identification counter); the table locks itself, only to search and
// fill it. Reading the device has a lock of its own, the drain lock: only
// one processor at a time reads frames from a device and delivers them, so
// they are delivered in the order the card received them.

#include "ip/ipv4.h"
#include "link/neighbours.h"
#include "qos/modules/netstack.h"
#include "qos/net/network_device.h"
#include "qos/spinlock.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace netstack {

// One address of an interface and the network it is on
struct AddressSetting {
	ipv4::Address address;
	std::uint8_t prefix_length = 0;	// 24: 255.255.255.0

	[[nodiscard]] bool is_on_network(ipv4::Address other) const;
	[[nodiscard]] ipv4::Address network_broadcast() const;
};

struct InterfaceConfig {
	static constexpr std::uint32_t MAX_ADDRESSES = 8;

	std::array<AddressSetting, MAX_ADDRESSES> addresses{};
	std::uint32_t address_count = 0;
	std::optional<ipv4::Address> gateway;
};

class Interface {
public:
	Interface(qos::net::NetworkDevice &device, const InterfaceConfig &config);

	qos::net::NetworkDevice &device() const { return device_; }

	// Its neighbours are forgotten: they may be another network's
	void set_config(const InterfaceConfig &config);

	// Every frame passes here, to be counted
	[[nodiscard]] bool send(std::span<const std::byte> frame);
	[[nodiscard]] std::uint32_t receive(std::span<std::byte> buffer);
	[[nodiscard]] FrameCounts frame_counts() const;

	[[nodiscard]] bool has_address(ipv4::Address address) const;

	// Whether a packet to destination is for this host: one of its
	// addresses, the broadcast address or one of their networks' broadcasts
	[[nodiscard]] bool is_addressed_to(ipv4::Address destination) const;

	// Whether destination is on one of its networks (or the broadcast
	// address): reached directly, without the gateway
	[[nodiscard]] bool is_on_link(ipv4::Address destination) const;

	// Where a packet to destination goes on this link: destination itself
	// when it is on the link, else the gateway; nothing without one
	[[nodiscard]] std::optional<ipv4::Address> next_hop(ipv4::Address destination) const;

	// The address to send to next_hop from: the one on its network, else
	// the first; nothing without addresses
	[[nodiscard]] std::optional<ipv4::Address> source_for(ipv4::Address next_hop) const;

	[[nodiscard]] std::optional<qos::net::MacAddress> neighbour(ipv4::Address address);
	void remember(ipv4::Address address, const qos::net::MacAddress &mac);

	// A new identification for a packet sent from here
	std::uint16_t next_identification();

	// Become the one that reads the device (true), or learn that another
	// processor does (false: don't wait for it); end_draining after
	[[nodiscard]] bool try_begin_draining();
	void end_draining();

private:
	qos::net::NetworkDevice &device_;
	InterfaceConfig config_;
	Neighbours neighbours_;
	std::uint16_t identification_ = 0;
	FrameCounts counts_{};	// only atomically
	mutable qos::SpinLock lock_;	// config_, neighbours_, identification_
	qos::SpinLock drain_lock_;	// reading the device
};

class Interfaces {
public:
	static constexpr std::uint32_t CAPACITY = 8;
	static constexpr std::uint32_t MAX_DRIVER_NAME = 15;

	enum class AddResult : std::uint8_t {
		ADDED,
		BAD_DRIVER,		// an empty or too long name
		NO_ROOM,		// the table is full
		TOO_MANY_ADDRESSES,	// the interface has MAX_ADDRESSES already
		OTHER_GATEWAY,		// it has another gateway already
	};

	// An address for driver's device number (and the gateway, if one is
	// given and it has none yet)
	struct NewAddress {
		std::string_view driver;
		std::uint32_t number;
		AddressSetting setting;
		std::optional<ipv4::Address> gateway;
		AddResult result;	// from replace()
	};

	// These addresses instead of all there are. An interface left without
	// one stays (find()'s pointers), and sends nothing
	void replace(std::span<NewAddress> addresses);

	// The interface of driver's device number, nullptr if it has no
	// settings or the device isn't there (yet). Interfaces are never
	// removed, so it stays valid.
	[[nodiscard]] Interface *find(std::string_view driver, std::uint32_t number);

	// The settings of driver's device number; nothing if it has none
	[[nodiscard]] std::optional<InterfaceConfig> settings(std::string_view driver, std::uint32_t number);

	// The interfaces whose device is there, in the order their settings came
	struct Present {
		std::array<Interface *, CAPACITY> interfaces{};
		std::uint32_t count = 0;
	};
	[[nodiscard]] Present present();

	// The interface that has address, nullptr if none
	[[nodiscard]] Interface *owner_of(ipv4::Address address);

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

	AddResult add_held(const NewAddress &address);
	Entry *find_held(std::string_view driver, std::uint32_t number);
	Interface *interface_of_held(Entry &entry);

	Entry entries_[CAPACITY]{};
	qos::SpinLock lock_;
};

} // namespace netstack
