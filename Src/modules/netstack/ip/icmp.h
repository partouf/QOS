#pragma once

// ICMP (RFC 792) over IPv4: only the echo, ping's question and its answer.
// The answer is the question's bytes, with another type and checksum. This
// host's questions have the identifier IDENTIFIER and count in their
// sequence number (echo_requests.h).
//
//   if (netstack::icmp::is_echo_request(*packet)) { ... }	// an ipv4::Packet

#include "ip/ipv4.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace netstack::icmp {

constexpr std::uint32_t HEADER_SIZE = 8;	// type, code, checksum; the echo's identifier and sequence number

// Whether the IPv4 packet carries a whole echo request with a right checksum
[[nodiscard]] bool is_echo_request(const ipv4::Packet &packet);

// The answer to request (the payload of a packet is_echo_request accepts)
// into reply, which must be as long; false if it isn't
[[nodiscard]] bool write_echo_reply(std::span<std::byte> reply, std::span<const std::byte> request);

constexpr std::uint16_t IDENTIFIER = 0x5153;

// The echo request with that sequence number: message's header; the data
// after it stays as it is. False if a header doesn't fit
[[nodiscard]] bool write_echo_request(std::span<std::byte> message, std::uint16_t sequence);

// The sequence number of the request the IPv4 packet answers, if it is a
// whole reply to one of this host's
[[nodiscard]] std::optional<std::uint16_t> answered_sequence(const ipv4::Packet &packet);

} // namespace netstack::icmp
