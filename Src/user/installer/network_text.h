#pragma once
// The network's settings as text: what is typed, and the files made of it.
// Pure (host-tested, tools/tests/installer_test.cpp).
#include "ip/ipv4.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace installer::network_text {

struct AddressOnNetwork {
	netstack::ipv4::Address address;
	std::uint32_t prefix_length;
};

// "192.168.1.20/24"; nothing for anything else, or if it can't be a
// machine's (its network's own or broadcast address, 127.x.x.x, ...)
std::optional<AddressOnNetwork> address_in(std::string_view text);

bool is_on_network(const AddressOnNetwork &network, netstack::ipv4::Address other);

// The network's first address, where a router often is
netstack::ipv4::Address first_of(const AddressOnNetwork &network);

std::string text_of(netstack::ipv4::Address address);

struct Settings {
	std::string driver;
	std::uint32_t number;
	AddressOnNetwork address;
	netstack::ipv4::Address gateway;
	netstack::ipv4::Address nameserver;
};

std::string network_conf(const Settings &settings);
std::string resolv_conf(const Settings &settings);

} // namespace installer::network_text
