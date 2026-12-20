#pragma once

// ICMP (RFC 792) over IPv4: only the echo, ping's question and its answer.
// The answer is the question's bytes, with another type and checksum.
//
//   if (netstack::icmp::is_echo_request(*packet)) { ... }	// an ipv4::Packet

#include "ip/ipv4.h"

#include <cstddef>
#include <cstdint>
#include <span>

namespace netstack::icmp {

constexpr std::uint32_t HEADER_SIZE = 8;	// type, code, checksum; the echo's identifier and sequence number

// Whether the IPv4 packet carries a whole echo request with a right checksum
[[nodiscard]] bool is_echo_request(const ipv4::Packet &packet);

// The answer to request (the payload of a packet is_echo_request accepts)
// into reply, which must be as long; false if it isn't
[[nodiscard]] bool write_echo_reply(std::span<std::byte> reply, std::span<const std::byte> request);

} // namespace netstack::icmp
