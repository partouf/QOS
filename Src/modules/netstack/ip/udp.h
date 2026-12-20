#pragma once

// UDP (RFC 768) over IPv4: the 8-byte header with ports, length and the
// checksum over a pseudo-header (source and destination address, protocol,
// length), the header and the payload. Which port belongs to whom is not
// this file's concern.
//
//   const auto datagram = netstack::udp::read(*packet);	// an ipv4::Packet
//   if (datagram && datagram->destination == netstack::udp::Port{5000}) { ... datagram->payload ... }

#include "ip/ipv4.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>

namespace netstack::udp {

// A port: Port{53}
struct Port {
	std::uint16_t value = 0;

	friend constexpr bool operator==(Port, Port) = default;
};

// Where a datagram comes from or goes to
struct Endpoint {
	ipv4::Address address;
	Port port;

	friend constexpr bool operator==(const Endpoint &, const Endpoint &) = default;
};

constexpr std::uint32_t HEADER_SIZE = 8;
constexpr std::uint32_t MAX_PAYLOAD = ipv4::MAX_PACKET - ipv4::HEADER_SIZE - HEADER_SIZE;

// A received datagram, read: its payload points into the packet's
struct Datagram {
	Endpoint source;
	Endpoint destination;
	std::span<const std::byte> payload;
};

enum class Refusal : std::uint8_t {
	NOT_UDP,	// the packet's protocol isn't Protocol::UDP
	TOO_SHORT,	// less than a header
	BAD_LENGTH,	// below the header, or past the packet's payload
	BAD_CHECKSUM,	// wrong (0 means the sender gave none: accepted)
};

// Check and read the datagram an IPv4 packet carries
[[nodiscard]] std::expected<Datagram, Refusal> read(const ipv4::Packet &packet);

// Write the header into datagram's first HEADER_SIZE bytes, in front of the
// payload already in place after them (datagram: header and payload,
// whole), with the checksum for these endpoints (their addresses are the
// IPv4 header's that will carry it); false if datagram is shorter than a
// header or longer than HEADER_SIZE + MAX_PAYLOAD
[[nodiscard]] bool write_header(std::span<std::byte> datagram, const Endpoint &source, const Endpoint &destination);

} // namespace netstack::udp
