#pragma once

// IPv4 (RFC 791), extremely basic: one packet carries one whole payload.
// Received packets are checked and read (options skipped; fragments
// refused, since nothing reassembles them); sent packets get a 20-byte
// header without options, "don't fragment" set. Routing, the link below
// and the protocols above are not this file's concern.
//
//   const auto packet = netstack::ipv4::read(bytes);
//   if (!packet) { ... packet.error() says why ... }
//   if (packet->protocol == netstack::ipv4::Protocol::UDP) { ... packet->payload ... }

#include "ip/checksum.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string_view>

namespace netstack::ipv4 {

// An address: 10.0.2.15 is Address{10, 0, 2, 15}
class Address {
public:
	constexpr Address() = default;
	constexpr Address(const std::uint8_t a, const std::uint8_t b, const std::uint8_t c, const std::uint8_t d)
		: value_{std::uint32_t{a} << 24 | std::uint32_t{b} << 16 | std::uint32_t{c} << 8 | d}
	{
	}
	static constexpr Address from_value(const std::uint32_t value)
	{
		Address address;
		address.value_ = value;
		return address;
	}

	constexpr std::uint32_t value() const { return value_; }	// as the header has it
	constexpr std::uint8_t octet(const std::uint32_t index) const	// 0: the first ("10" of 10.0.2.15)
	{
		return static_cast<std::uint8_t>(value_ >> (8 * (3 - index)));
	}

	friend constexpr bool operator==(Address, Address) = default;

private:
	std::uint32_t value_ = 0;
};

// The address in its text form, "10.0.2.15" (four decimal numbers up to
// 255, nothing else); nothing if it isn't one
[[nodiscard]] std::optional<Address> parse_address(std::string_view text);

constexpr Address ANY{0, 0, 0, 0};
constexpr Address BROADCAST{255, 255, 255, 255};

// What a packet carries (the header's protocol field)
enum class Protocol : std::uint8_t {
	ICMP = 1,
	TCP = 6,
	UDP = 17,
};

constexpr std::uint32_t HEADER_SIZE = 20;		// without options, as written
constexpr std::uint32_t MAX_PACKET = 0xFFFF;		// the total length field's limit
constexpr std::uint8_t DEFAULT_TTL = 64;

// A received packet, read: its payload points into the bytes it was read
// from
struct Packet {
	Address source;
	Address destination;
	Protocol protocol{};	// may be one Protocol doesn't name
	std::uint8_t ttl = 0;
	std::uint16_t identification = 0;
	std::span<const std::byte> payload;
};

// Why a received packet was refused
enum class Refusal : std::uint8_t {
	TOO_SHORT,		// less than a header
	NOT_VERSION_4,
	BAD_HEADER_LENGTH,	// IHL below 5, or past the bytes
	BAD_TOTAL_LENGTH,	// below the header, or past the bytes
	BAD_CHECKSUM,
	FRAGMENT,		// more fragments follow, or not the first
};

// Check and read the packet at the start of bytes (bytes may be longer:
// Ethernet pads short frames; the total length decides)
[[nodiscard]] std::expected<Packet, Refusal> read(std::span<const std::byte> bytes);

// What a packet to send says about itself
struct Header {
	Address source;
	Address destination;
	Protocol protocol{};
	std::uint8_t ttl = DEFAULT_TTL;
	std::uint16_t identification = 0;	// for fragments; any value will do with "don't fragment"
};

// Write the header into packet's first HEADER_SIZE bytes, in front of the
// payload already in place after them (packet: header and payload, whole);
// false if packet is shorter than a header or longer than MAX_PACKET
[[nodiscard]] bool write_header(std::span<std::byte> packet, const Header &header);

// The checksum of the pseudo-header that UDP's and TCP's checksums cover
// (RFC 768, RFC 9293 §3.1): the addresses, the protocol and the length of
// the datagram or segment; add the datagram or segment to it
[[nodiscard]] Checksum pseudo_header_sum(Address source, Address destination, Protocol protocol, std::uint16_t length);

} // namespace netstack::ipv4
