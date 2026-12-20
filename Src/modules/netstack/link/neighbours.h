#pragma once

// The neighbours: which MAC each IPv4 address on the local network has, as
// ARP told us (RFC 826: every ARP message's sender is worth remembering).
// A fixed number of entries; when full, the one used longest ago makes
// room. No expiry yet (that needs the clock): a neighbour that changes its
// MAC is corrected by its next ARP message. Not locked: the module that
// owns the table locks it.
//
//   netstack::Neighbours neighbours;
//   neighbours.remember(message.sender_address, message.sender_mac);
//   if (const auto mac = neighbours.find(gateway)) { ... *mac ... }

#include "ip/ipv4.h"
#include "qos/net/network_device.h"

#include <cstdint>
#include <optional>

namespace netstack {

class Neighbours {
public:
	static constexpr std::uint32_t CAPACITY = 16;

	// The MAC address known for address (and it counts as used now)
	[[nodiscard]] std::optional<qos::net::MacAddress> find(ipv4::Address address);

	// Remember (or correct) the MAC address of address
	void remember(ipv4::Address address, const qos::net::MacAddress &mac);

	// Whether address is in the table (without counting as a use)
	[[nodiscard]] bool has(ipv4::Address address) const;

private:
	struct Entry {
		ipv4::Address address;
		qos::net::MacAddress mac{};
		std::uint32_t last_used = 0;	// 0: a free entry
	};

	Entry *entry_of(ipv4::Address address);

	Entry entries_[CAPACITY]{};
	std::uint32_t clock_ = 0;	// counts uses: the order, not the time
};

} // namespace netstack
