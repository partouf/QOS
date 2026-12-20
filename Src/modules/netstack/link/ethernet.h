#pragma once

// Ethernet II frames, as qos::net::NetworkDevice sends and receives them:
// destination MAC, source MAC, EtherType, payload (the card adds and
// checks the checksum; no VLAN tags). Received frames may carry padding
// after their payload (the minimum frame is 60 bytes): the protocol inside
// knows its own length.
//
//   const auto frame = netstack::ethernet::read(bytes);
//   if (frame && frame->type == netstack::ethernet::EtherType::IPV4) { ... frame->payload ... }

#include "qos/net/network_device.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>

namespace netstack::ethernet {

// What a frame carries (the header's EtherType)
enum class EtherType : std::uint16_t {
	IPV4 = 0x0800,
	ARP = 0x0806,
};

constexpr std::uint32_t HEADER_SIZE = qos::net::HEADER_SIZE;	// 14
constexpr std::uint32_t MAX_PAYLOAD = qos::net::MAX_PAYLOAD;	// 1500: the MTU IP may use

// A received frame, read: its payload points into the bytes it was read
// from
struct Frame {
	qos::net::MacAddress destination;
	qos::net::MacAddress source;
	EtherType type{};	// may be one EtherType doesn't name
	std::span<const std::byte> payload;
};

enum class Refusal : std::uint8_t {
	TOO_SHORT,	// less than a header
	TOO_LONG,	// more than a header and MAX_PAYLOAD
};

[[nodiscard]] std::expected<Frame, Refusal> read(std::span<const std::byte> bytes);

// Who a frame goes to and comes from, and what it carries
struct Header {
	qos::net::MacAddress destination;
	qos::net::MacAddress source;
	EtherType type{};
};

// Write the header into frame's first HEADER_SIZE bytes, in front of the
// payload already in place after them (frame: header and payload, whole);
// false if frame is shorter than a header or longer than a header and
// MAX_PAYLOAD
[[nodiscard]] bool write_header(std::span<std::byte> frame, const Header &header);

} // namespace netstack::ethernet
