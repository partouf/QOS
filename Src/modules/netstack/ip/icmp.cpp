// ICMP's echo (see icmp.h)
#include "ip/icmp.h"
#include "byte_order.h"
#include "ip/checksum.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>

namespace netstack::icmp::detail {

// Header offsets
constexpr std::uint32_t TYPE = 0;
constexpr std::uint32_t CODE = 1;
constexpr std::uint32_t CHECKSUM = 2;

constexpr std::byte ECHO_REPLY{0};
constexpr std::byte ECHO_REQUEST{8};

std::uint16_t checksum_of(const std::span<const std::byte> message)
{
	Checksum sum;
	sum.add(message);
	return sum.result();
}

} // namespace netstack::icmp::detail

namespace netstack::icmp {

bool is_echo_request(const ipv4::Packet &packet)
{
	const auto message = packet.payload;
	return packet.protocol == ipv4::Protocol::ICMP && message.size() >= HEADER_SIZE
		&& message[detail::TYPE] == detail::ECHO_REQUEST && message[detail::CODE] == std::byte{0}
		&& detail::checksum_of(message) == 0;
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

} // namespace netstack::icmp
