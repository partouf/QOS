// ICMP's echo (see icmp.h)
#include "ip/icmp.h"
#include "byte_order.h"
#include "ip/checksum.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace netstack::icmp::detail {

// Header offsets
constexpr std::uint32_t TYPE = 0;
constexpr std::uint32_t CODE = 1;
constexpr std::uint32_t CHECKSUM = 2;
constexpr std::uint32_t IDENTIFIER_AT = 4;
constexpr std::uint32_t SEQUENCE_AT = 6;

constexpr std::byte ECHO_REPLY{0};
constexpr std::byte ECHO_REQUEST{8};

std::uint16_t checksum_of(const std::span<const std::byte> message)
{
	Checksum sum;
	sum.add(message);
	return sum.result();
}

// A whole message of that type, with a right checksum
bool is_echo(const ipv4::Packet &packet, const std::byte type)
{
	const auto message = packet.payload;
	return packet.protocol == ipv4::Protocol::ICMP && message.size() >= HEADER_SIZE && message[TYPE] == type
		&& message[CODE] == std::byte{0} && checksum_of(message) == 0;
}

} // namespace netstack::icmp::detail

namespace netstack::icmp {

bool is_echo_request(const ipv4::Packet &packet)
{
	return detail::is_echo(packet, detail::ECHO_REQUEST);
}

bool write_echo_reply(const std::span<std::byte> reply, const std::span<const std::byte> request)
{
	if (request.size() < HEADER_SIZE || reply.size() != request.size()) {
		return false;
	}
	std::ranges::copy(request, reply.begin());
	reply[detail::TYPE] = detail::ECHO_REPLY;
	write16(reply.data() + detail::CHECKSUM, 0);
	write16(reply.data() + detail::CHECKSUM, detail::checksum_of(reply));
	return true;
}

bool write_echo_request(const std::span<std::byte> message, const std::uint16_t sequence)
{
	if (message.size() < HEADER_SIZE) {
		return false;
	}
	message[detail::TYPE] = detail::ECHO_REQUEST;
	message[detail::CODE] = std::byte{0};
	write16(message.data() + detail::CHECKSUM, 0);
	write16(message.data() + detail::IDENTIFIER_AT, IDENTIFIER);
	write16(message.data() + detail::SEQUENCE_AT, sequence);
	write16(message.data() + detail::CHECKSUM, detail::checksum_of(message));
	return true;
}

std::optional<std::uint16_t> answered_sequence(const ipv4::Packet &packet)
{
	if (!detail::is_echo(packet, detail::ECHO_REPLY) || read16(packet.payload.data() + detail::IDENTIFIER_AT) != IDENTIFIER) {
		return std::nullopt;
	}
	return read16(packet.payload.data() + detail::SEQUENCE_AT);
}

} // namespace netstack::icmp
