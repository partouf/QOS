// IPv4 packets (see ipv4.h)
#include "ip/ipv4.h"
#include "byte_order.h"
#include "ip/checksum.h"

#include <cstddef>
#include <cstdint>
#include <charconv>
#include <expected>
#include <optional>
#include <span>
#include <string_view>

namespace netstack::ipv4::detail {

// Header offsets
constexpr std::uint32_t VERSION_AND_LENGTH = 0;	// version (high 4 bits), IHL in words (low 4)
constexpr std::uint32_t SERVICE = 1;		// DSCP/ECN
constexpr std::uint32_t TOTAL_LENGTH = 2;
constexpr std::uint32_t IDENTIFICATION = 4;
constexpr std::uint32_t FLAGS_AND_OFFSET = 6;	// flags (high 3 bits), fragment offset in 8 bytes (low 13)
constexpr std::uint32_t TTL = 8;
constexpr std::uint32_t PROTOCOL = 9;
constexpr std::uint32_t CHECKSUM = 10;
constexpr std::uint32_t SOURCE = 12;
constexpr std::uint32_t DESTINATION = 16;

constexpr std::uint8_t VERSION = 4;
constexpr std::uint32_t MIN_WORDS = 5;			// IHL without options
constexpr std::uint16_t DONT_FRAGMENT = 0x4000;
constexpr std::uint16_t MORE_FRAGMENTS = 0x2000;
constexpr std::uint16_t FRAGMENT_OFFSET = 0x1FFF;

} // namespace netstack::ipv4::detail

namespace netstack::ipv4 {

std::expected<Packet, Refusal> read(const std::span<const std::byte> bytes)
{
	namespace detail = netstack::ipv4::detail;
	if (bytes.size() < HEADER_SIZE) {
		return std::unexpected(Refusal::TOO_SHORT);
	}
	const auto *header = bytes.data();
	const auto version_and_length = std::to_integer<std::uint8_t>(header[detail::VERSION_AND_LENGTH]);
	if ((version_and_length >> 4) != detail::VERSION) {
		return std::unexpected(Refusal::NOT_VERSION_4);
	}
	const std::uint32_t header_size = (version_and_length & 0xF) * 4u;
	if (header_size < detail::MIN_WORDS * 4 || header_size > bytes.size()) {
		return std::unexpected(Refusal::BAD_HEADER_LENGTH);
	}
	const std::uint32_t total = read16(header + detail::TOTAL_LENGTH);
	if (total < header_size || total > bytes.size()) {
		return std::unexpected(Refusal::BAD_TOTAL_LENGTH);
	}
	Checksum sum;
	sum.add(bytes.first(header_size));
	if (sum.result() != 0) {
		return std::unexpected(Refusal::BAD_CHECKSUM);
	}
	const auto fragment = read16(header + detail::FLAGS_AND_OFFSET);
	if ((fragment & detail::MORE_FRAGMENTS) != 0 || (fragment & detail::FRAGMENT_OFFSET) != 0) {
		return std::unexpected(Refusal::FRAGMENT);
	}
	return Packet{
		.source = Address::from_value(read32(header + detail::SOURCE)),
		.destination = Address::from_value(read32(header + detail::DESTINATION)),
		.protocol = static_cast<Protocol>(header[detail::PROTOCOL]),
		.ttl = std::to_integer<std::uint8_t>(header[detail::TTL]),
		.identification = read16(header + detail::IDENTIFICATION),
		.payload = bytes.subspan(header_size, total - header_size),
	};
}

std::optional<Address> parse_address(std::string_view text)
{
	std::uint8_t octets[4];
	for (std::uint32_t i = 0; i < 4; ++i) {
		const auto dot = text.find('.');
		const bool is_last = i == 3;
		if (is_last != (dot == std::string_view::npos)) {
			return std::nullopt;
		}
		const auto part = text.substr(0, dot);
		const auto [end, error] = std::from_chars(part.data(), part.data() + part.size(), octets[i]);
		if (part.empty() || error != std::errc{} || end != part.data() + part.size()) {
			return std::nullopt;
		}
		text = is_last ? std::string_view{} : text.substr(dot + 1);
	}
	return Address{octets[0], octets[1], octets[2], octets[3]};
}

bool write_header(const std::span<std::byte> packet, const Header &header)
{
	namespace detail = netstack::ipv4::detail;
	if (packet.size() < HEADER_SIZE || packet.size() > MAX_PACKET) {
		return false;
	}
	auto *bytes = packet.data();
	bytes[detail::VERSION_AND_LENGTH] = std::byte{detail::VERSION << 4 | detail::MIN_WORDS};
	bytes[detail::SERVICE] = std::byte{0};
	write16(bytes + detail::TOTAL_LENGTH, static_cast<std::uint16_t>(packet.size()));
	write16(bytes + detail::IDENTIFICATION, header.identification);
	write16(bytes + detail::FLAGS_AND_OFFSET, detail::DONT_FRAGMENT);
	bytes[detail::TTL] = std::byte{header.ttl};
	bytes[detail::PROTOCOL] = static_cast<std::byte>(header.protocol);
	write16(bytes + detail::CHECKSUM, 0);
	write32(bytes + detail::SOURCE, header.source.value());
	write32(bytes + detail::DESTINATION, header.destination.value());
	Checksum sum;
	sum.add(packet.first(HEADER_SIZE));
	write16(bytes + detail::CHECKSUM, sum.result());
	return true;
}

Checksum pseudo_header_sum(const Address source, const Address destination, const Protocol protocol,
	const std::uint16_t length)
{
	Checksum sum;
	sum.add32(source.value());
	sum.add32(destination.value());
	sum.add16(static_cast<std::uint16_t>(protocol));	// a zero byte, then the protocol
	sum.add16(length);
	return sum;
}

} // namespace netstack::ipv4
