#pragma once

// Addresses as text and back, as inet_pton, inet_ntop and inet_aton have
// them (Linux's behaviour, which the host tests compare against): pure,
// standard headers only.

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace qos::posix::address_text {

using Ipv4 = std::array<std::uint8_t, 4>;	// network order: 10.0.2.15 is {10, 0, 2, 15}
using Ipv6 = std::array<std::uint8_t, 16>;

// "a.b.c.d", four decimal numbers up to 255 without leading zeros (inet_pton)
[[nodiscard]] std::optional<Ipv4> parse_ipv4(std::string_view text);

// The classic forms inet_aton takes: "a.b.c.d", "a.b.c" (c 16 bits), "a.b"
// (b 24 bits), "a" (32 bits), each number decimal, octal (0...) or hex (0x...)
[[nodiscard]] std::optional<Ipv4> parse_ipv4_classic(std::string_view text);

// IPv6's text: eight groups, "::" for a run of zero groups, an IPv4 tail
[[nodiscard]] std::optional<Ipv6> parse_ipv6(std::string_view text);

// The text, '\0'-terminated, into out; its length, nothing if out is too
// small. IPv6 as RFC 5952 writes it, and the IPv4-mapped and -compatible
// forms with an IPv4 tail, as Linux does.
[[nodiscard]] std::optional<std::size_t> format_ipv4(const Ipv4 &address, std::span<char> out);
[[nodiscard]] std::optional<std::size_t> format_ipv6(const Ipv6 &address, std::span<char> out);

} // namespace qos::posix::address_text
