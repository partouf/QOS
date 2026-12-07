// UDP datagrams (see udp.h)
#include "udp.h"
#include "byte_order.h"
#include "checksum.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>

namespace netstack::udp::detail {

// Header offsets
constexpr std::uint32_t SOURCE_PORT = 0;
constexpr std::uint32_t DESTINATION_PORT = 2;
constexpr std::uint32_t LENGTH = 4;
constexpr std::uint32_t CHECKSUM = 6;

constexpr std::uint16_t NO_CHECKSUM = 0;
constexpr std::uint16_t ZERO_SENT_AS = 0xFFFF;	// a computed 0 is sent as all ones (0 means "none")

// The checksum over the pseudo-header and the datagram (its checksum field
// included: 0 when computing it, as received when checking)
std::uint16_t checksum_of(const ipv4::Address source, const ipv4::Address destination,
	const std::span<const std::byte> datagram)
{
	Checksum sum;
	sum.add32(source.value());
	sum.add32(destination.value());
	sum.add16(static_cast<std::uint16_t>(ipv4::Protocol::UDP));	// a zero byte, then the protocol
	sum.add16(static_cast<std::uint16_t>(datagram.size()));
	sum.add(datagram);
	return sum.result();
}

} // namespace netstack::udp::detail

namespace netstack::udp {

std::expected<Datagram, Refusal> read(const ipv4::Packet &packet)
{
	namespace detail = netstack::udp::detail;
	if (packet.protocol != ipv4::Protocol::UDP) {
		return std::unexpected(Refusal::NOT_UDP);
	}
	const auto bytes = packet.payload;
	if (bytes.size() < HEADER_SIZE) {
		return std::unexpected(Refusal::TOO_SHORT);
	}
	const std::uint32_t length = read16(bytes.data() + detail::LENGTH);
	if (length < HEADER_SIZE || length > bytes.size()) {
		return std::unexpected(Refusal::BAD_LENGTH);
	}
	const auto whole = bytes.first(length);
	if (read16(bytes.data() + detail::CHECKSUM) != detail::NO_CHECKSUM
		&& detail::checksum_of(packet.source, packet.destination, whole) != 0) {
		return std::unexpected(Refusal::BAD_CHECKSUM);
	}
	return Datagram{
		.source = {packet.source, Port{read16(bytes.data() + detail::SOURCE_PORT)}},
		.destination = {packet.destination, Port{read16(bytes.data() + detail::DESTINATION_PORT)}},
		.payload = whole.subspan(HEADER_SIZE),
	};
}

bool write_header(const std::span<std::byte> datagram, const Endpoint &source, const Endpoint &destination)
{
	namespace detail = netstack::udp::detail;
	if (datagram.size() < HEADER_SIZE || datagram.size() > HEADER_SIZE + MAX_PAYLOAD) {
		return false;
	}
	auto *bytes = datagram.data();
	write16(bytes + detail::SOURCE_PORT, source.port.value);
	write16(bytes + detail::DESTINATION_PORT, destination.port.value);
	write16(bytes + detail::LENGTH, static_cast<std::uint16_t>(datagram.size()));
	write16(bytes + detail::CHECKSUM, detail::NO_CHECKSUM);
	const auto checksum = detail::checksum_of(source.address, destination.address, datagram);
	write16(bytes + detail::CHECKSUM, checksum == 0 ? detail::ZERO_SENT_AS : checksum);
	return true;
}

} // namespace netstack::udp
