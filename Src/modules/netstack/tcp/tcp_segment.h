#pragma once

// TCP segments (RFC 9293 §3.1) over IPv4: the header with ports, sequence
// and acknowledgement numbers, flags, window, the checksum over the
// pseudo-header, the header and the payload, and options. Of the options
// only MSS and window scale are read and written; SACK, timestamps and any
// other are skipped (their lengths checked), NOP and EOL as they are. What
// a connection does with a segment is tcp_connection.h's concern.
//
//   const auto segment = netstack::tcp::read(*packet);	// an ipv4::Packet
//   if (segment && segment->header.flags.has(netstack::tcp::Flag::SYN)) { ... segment->header.mss ... }

#include "ip/checksum.h"
#include "ip/ipv4.h"
#include "tcp/tcp_sequence.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>

namespace netstack::tcp {

// A port: Port{23}
struct Port {
	std::uint16_t value = 0;

	friend constexpr bool operator==(Port, Port) = default;
};

// One end of a connection
struct Endpoint {
	ipv4::Address address;
	Port port;

	friend constexpr bool operator==(const Endpoint &, const Endpoint &) = default;
};

enum class Flag : std::uint8_t {
	FIN = 0x01,
	SYN = 0x02,
	RST = 0x04,
	PSH = 0x08,
	ACK = 0x10,
	URG = 0x20,
};

// A set of flags: Flags{Flag::SYN} | Flag::ACK
class Flags {
public:
	constexpr Flags() = default;
	constexpr Flags(const Flag flag) : bits_{static_cast<std::uint8_t>(flag)} {}
	static constexpr Flags from_bits(const std::uint8_t bits)
	{
		Flags flags;
		flags.bits_ = bits;
		return flags;
	}

	constexpr std::uint8_t bits() const { return bits_; }
	constexpr bool has(const Flag flag) const { return (bits_ & static_cast<std::uint8_t>(flag)) != 0; }

	friend constexpr Flags operator|(const Flags a, const Flags b) { return from_bits(a.bits_ | b.bits_); }
	friend constexpr bool operator==(Flags, Flags) = default;

private:
	std::uint8_t bits_ = 0;
};

constexpr std::uint32_t HEADER_SIZE = 20;	// without options
constexpr std::uint32_t MSS_OPTION_SIZE = 4;
constexpr std::uint32_t WINDOW_SCALE_OPTION_SIZE = 4;	// with a NOP in front
constexpr std::uint8_t MAX_WINDOW_SCALE = 14;	// RFC 7323 §2.3
constexpr std::uint32_t MAX_HEADER_SIZE = 60;

// What a segment says about itself
struct Header {
	Port source_port{};
	Port destination_port{};
	SequenceNumber sequence{};
	SequenceNumber acknowledgement{};	// valid with Flag::ACK
	Flags flags{};
	std::uint16_t window = 0;	// as the segment has it: not scaled
	std::uint16_t urgent_pointer = 0;
	std::optional<std::uint16_t> mss{};	// the MSS option (sent only with SYN)
	std::optional<std::uint8_t> window_scale{};	// the window scale option (the same), at most MAX_WINDOW_SCALE
};

// A received segment, read: its payload points into the packet's
struct Segment {
	Endpoint source{};
	Endpoint destination{};
	Header header{};
	std::span<const std::byte> payload{};

	// How much sequence space it takes: its payload, SYN and FIN one each
	[[nodiscard]] std::uint32_t length() const;
};

enum class Refusal : std::uint8_t {
	NOT_TCP,		// the packet's protocol isn't Protocol::TCP
	TOO_SHORT,		// less than a header
	BAD_HEADER_LENGTH,	// the data offset below 5 words, or past the packet
	BAD_OPTION,		// an option's length below 2 or past the header, a bad MSS or window scale option
	BAD_CHECKSUM,
};

// Check and read the segment an IPv4 packet carries
[[nodiscard]] std::expected<Segment, Refusal> read(const ipv4::Packet &packet);

// The header's size as written: HEADER_SIZE and its options'
[[nodiscard]] std::uint32_t header_size(const Header &header);

// Write the header into segment's first header_size(header) bytes, in front
// of the payload already in place after them (segment: header and payload,
// whole), with the checksum for these addresses (the IPv4 header's that
// will carry it); payload_sum is the payload's own sum if the caller
// summed it while copying it in (Checksum::add_copied), else it is summed
// here. False if segment is shorter than the header or longer than a
// packet can carry.
[[nodiscard]] bool write_header(std::span<std::byte> segment, const Header &header, ipv4::Address source,
	ipv4::Address destination, const std::optional<Checksum> &payload_sum = std::nullopt);

} // namespace netstack::tcp
