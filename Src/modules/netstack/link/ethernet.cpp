// Ethernet II frames (see ethernet.h)
#include "link/ethernet.h"
#include "byte_order.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <span>

namespace netstack::ethernet::detail {

// Header offsets
constexpr std::uint32_t DESTINATION = 0;
constexpr std::uint32_t SOURCE = 6;
constexpr std::uint32_t TYPE = 12;

qos::net::MacAddress mac_at(const std::byte *bytes)
{
	qos::net::MacAddress mac;
	std::memcpy(mac.bytes, bytes, qos::net::MAC_SIZE);
	return mac;
}

} // namespace netstack::ethernet::detail

namespace netstack::ethernet {

std::expected<Frame, Refusal> read(const std::span<const std::byte> bytes)
{
	namespace detail = netstack::ethernet::detail;
	if (bytes.size() < HEADER_SIZE) {
		return std::unexpected(Refusal::TOO_SHORT);
	}
	if (bytes.size() > HEADER_SIZE + MAX_PAYLOAD) {
		return std::unexpected(Refusal::TOO_LONG);
	}
	return Frame{
		.destination = detail::mac_at(bytes.data() + detail::DESTINATION),
		.source = detail::mac_at(bytes.data() + detail::SOURCE),
		.type = static_cast<EtherType>(read16(bytes.data() + detail::TYPE)),
		.payload = bytes.subspan(HEADER_SIZE),
	};
}

bool write_header(const std::span<std::byte> frame, const Header &header)
{
	namespace detail = netstack::ethernet::detail;
	if (frame.size() < HEADER_SIZE || frame.size() > HEADER_SIZE + MAX_PAYLOAD) {
		return false;
	}
	std::memcpy(frame.data() + detail::DESTINATION, header.destination.bytes, qos::net::MAC_SIZE);
	std::memcpy(frame.data() + detail::SOURCE, header.source.bytes, qos::net::MAC_SIZE);
	write16(frame.data() + detail::TYPE, static_cast<std::uint16_t>(header.type));
	return true;
}

} // namespace netstack::ethernet
