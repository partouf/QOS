#pragma once

// ARP (RFC 826) for IPv4 over Ethernet: the 28-byte message that asks
// "who has this IPv4 address?" (a request, broadcast) and answers "I have,
// at this MAC" (a reply). Only that pairing: other hardware or protocol
// types are refused. Remembering the answers is neighbours.h's concern.
//
//   const auto message = netstack::arp::read(frame->payload);
//   if (message) {
//       if (const auto reply = netstack::arp::answer(*message, own_mac, own_address)) { ... send *reply ... }
//   }

#include "ip/ipv4.h"
#include "qos/net/network_device.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>

namespace netstack::arp {

enum class Operation : std::uint16_t {
	REQUEST = 1,
	REPLY = 2,
};

struct Message {
	Operation operation{};
	qos::net::MacAddress sender_mac;
	ipv4::Address sender_address;
	qos::net::MacAddress target_mac;	// a request's is unknown: zeros
	ipv4::Address target_address;
};

constexpr std::uint32_t SIZE = 28;

enum class Refusal : std::uint8_t {
	TOO_SHORT,		// less than SIZE (an Ethernet frame may have padding after it: ignored)
	NOT_ETHERNET_IPV4,	// another hardware or protocol type, or address sizes
	UNKNOWN_OPERATION,	// neither request nor reply
};

[[nodiscard]] std::expected<Message, Refusal> read(std::span<const std::byte> bytes);

// Write the message into bytes' first SIZE bytes; false if bytes is
// shorter
[[nodiscard]] bool write(std::span<std::byte> bytes, const Message &message);

// The request that asks who has target, from this host
[[nodiscard]] Message request(const qos::net::MacAddress &own_mac, ipv4::Address own_address, ipv4::Address target);

// The reply to received, if it is a request for own_address
[[nodiscard]] std::optional<Message> answer(const Message &received, const qos::net::MacAddress &own_mac,
	ipv4::Address own_address);

} // namespace netstack::arp
