// ARP messages (see arp.h)
#include "link/arp.h"
#include "byte_order.h"
#include "link/ethernet.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <optional>
#include <span>

namespace netstack::arp::detail {

// Message offsets
constexpr std::uint32_t HARDWARE_TYPE = 0;
constexpr std::uint32_t PROTOCOL_TYPE = 2;
constexpr std::uint32_t HARDWARE_SIZE = 4;
constexpr std::uint32_t PROTOCOL_SIZE = 5;
constexpr std::uint32_t OPERATION = 6;
constexpr std::uint32_t SENDER_MAC = 8;
constexpr std::uint32_t SENDER_ADDRESS = 14;
constexpr std::uint32_t TARGET_MAC = 18;
constexpr std::uint32_t TARGET_ADDRESS = 24;

constexpr std::uint16_t ETHERNET = 1;
constexpr std::uint8_t ADDRESS_SIZE = 4;	// IPv4

qos::net::MacAddress mac_at(const std::byte *bytes)
{
	qos::net::MacAddress mac;
	std::memcpy(mac.bytes, bytes, qos::net::MAC_SIZE);
	return mac;
}

} // namespace netstack::arp::detail

namespace netstack::arp {

std::expected<Message, Refusal> read(const std::span<const std::byte> bytes)
{
	namespace detail = netstack::arp::detail;
	if (bytes.size() < SIZE) {
		return std::unexpected(Refusal::TOO_SHORT);
	}
	const auto *message = bytes.data();
	if (read16(message + detail::HARDWARE_TYPE) != detail::ETHERNET
		|| read16(message + detail::PROTOCOL_TYPE) != static_cast<std::uint16_t>(ethernet::EtherType::IPV4)
		|| std::to_integer<std::uint8_t>(message[detail::HARDWARE_SIZE]) != qos::net::MAC_SIZE
		|| std::to_integer<std::uint8_t>(message[detail::PROTOCOL_SIZE]) != detail::ADDRESS_SIZE) {
		return std::unexpected(Refusal::NOT_ETHERNET_IPV4);
	}
	const auto operation = static_cast<Operation>(read16(message + detail::OPERATION));
	if (operation != Operation::REQUEST && operation != Operation::REPLY) {
		return std::unexpected(Refusal::UNKNOWN_OPERATION);
	}
	return Message{
		.operation = operation,
		.sender_mac = detail::mac_at(message + detail::SENDER_MAC),
		.sender_address = ipv4::Address::from_value(read32(message + detail::SENDER_ADDRESS)),
		.target_mac = detail::mac_at(message + detail::TARGET_MAC),
		.target_address = ipv4::Address::from_value(read32(message + detail::TARGET_ADDRESS)),
	};
}

bool write(const std::span<std::byte> bytes, const Message &message)
{
	namespace detail = netstack::arp::detail;
	if (bytes.size() < SIZE) {
		return false;
	}
	auto *out = bytes.data();
	write16(out + detail::HARDWARE_TYPE, detail::ETHERNET);
	write16(out + detail::PROTOCOL_TYPE, static_cast<std::uint16_t>(ethernet::EtherType::IPV4));
	out[detail::HARDWARE_SIZE] = std::byte{qos::net::MAC_SIZE};
	out[detail::PROTOCOL_SIZE] = std::byte{detail::ADDRESS_SIZE};
	write16(out + detail::OPERATION, static_cast<std::uint16_t>(message.operation));
	std::memcpy(out + detail::SENDER_MAC, message.sender_mac.bytes, qos::net::MAC_SIZE);
	write32(out + detail::SENDER_ADDRESS, message.sender_address.value());
	std::memcpy(out + detail::TARGET_MAC, message.target_mac.bytes, qos::net::MAC_SIZE);
	write32(out + detail::TARGET_ADDRESS, message.target_address.value());
	return true;
}

Message request(const qos::net::MacAddress &own_mac, const ipv4::Address own_address, const ipv4::Address target)
{
	return Message{
		.operation = Operation::REQUEST,
		.sender_mac = own_mac,
		.sender_address = own_address,
		.target_mac = {},
		.target_address = target,
	};
}

std::optional<Message> answer(const Message &received, const qos::net::MacAddress &own_mac, const ipv4::Address own_address)
{
	if (received.operation != Operation::REQUEST || received.target_address != own_address) {
		return std::nullopt;
	}
	return Message{
		.operation = Operation::REPLY,
		.sender_mac = own_mac,
		.sender_address = own_address,
		.target_mac = received.sender_mac,
		.target_address = received.sender_address,
	};
}

} // namespace netstack::arp
