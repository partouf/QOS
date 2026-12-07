// The link layer (see link.h)
#include "link.h"
#include "arp.h"
#include "ethernet.h"
#include "qos/modules/uptime.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace netstack::link::detail {

using Frame = std::array<std::byte, qos::net::MAX_FRAME>;

Ipv4Receiver ipv4_receiver;	// set by the module's init(), before anything is received

// Send an ARP message in its own frame
bool send_arp(Interface &interface, const arp::Message &message, const qos::net::MacAddress &destination)
{
	std::array<std::byte, ethernet::HEADER_SIZE + arp::SIZE> frame{};
	const auto own_mac = interface.device().mac_address();
	if (!ethernet::write_header(frame, {.destination = destination, .source = own_mac, .type = ethernet::EtherType::ARP})
		|| !arp::write(std::span{frame}.subspan(ethernet::HEADER_SIZE), message)) {
		return false;
	}
	return interface.device().send(frame);
}

// Read what the device received (ARP handled) until next_hop's MAC address
// is known or the time is up, asking again every ARP_RETRY
std::optional<qos::net::MacAddress> wait_for_neighbour(Interface &interface, const ipv4::Address next_hop)
{
	const auto own_mac = interface.device().mac_address();
	const auto source = interface.source_for(next_hop);
	if (!source) {
		return std::nullopt;
	}
	const auto request = arp::request(own_mac, *source, next_hop);
	const auto start = uptime::milliseconds();
	auto last_request = start;
	if (!send_arp(interface, request, qos::net::BROADCAST_MAC)) {
		return std::nullopt;
	}
	while (uptime::milliseconds() - start < ARP_TIMEOUT) {
		if (poll(interface)) {
			if (const auto mac = interface.neighbour(next_hop)) {
				return mac;
			}
			continue;
		}
		if (uptime::milliseconds() - last_request >= ARP_RETRY) {
			send_arp(interface, request, qos::net::BROADCAST_MAC);
			last_request = uptime::milliseconds();
		}
		asm volatile("pause");
	}
	return std::nullopt;
}

std::optional<qos::net::MacAddress> resolve(Interface &interface, const ipv4::Address next_hop)
{
	if (next_hop == ipv4::BROADCAST) {
		return qos::net::BROADCAST_MAC;
	}
	if (const auto mac = interface.neighbour(next_hop)) {
		return mac;
	}
	return wait_for_neighbour(interface, next_hop);
}

} // namespace netstack::link::detail

namespace netstack::link {

SendResult send_ipv4(Interface &interface, const std::span<std::byte> frame, const ipv4::Address next_hop)
{
	namespace detail = netstack::link::detail;
	const auto mac = detail::resolve(interface, next_hop);
	if (!mac) {
		return SendResult::NO_NEIGHBOUR;
	}
	if (!ethernet::write_header(frame, {.destination = *mac, .source = interface.device().mac_address(),
		.type = ethernet::EtherType::IPV4})) {
		return SendResult::TOO_BIG;
	}
	return interface.device().send(frame) ? SendResult::SENT : SendResult::DEVICE_REFUSED;
}

void set_ipv4_receiver(const Ipv4Receiver receiver)
{
	netstack::link::detail::ipv4_receiver = receiver;
}

bool poll(Interface &interface)
{
	netstack::link::detail::Frame received;
	const auto size = interface.device().receive(received);
	if (size == 0) {
		return false;
	}
	receive(interface, std::span{received}.first(size));
	return true;
}

void receive(Interface &interface, const std::span<const std::byte> bytes)
{
	namespace detail = netstack::link::detail;
	const auto frame = ethernet::read(bytes);
	if (!frame) {
		return;
	}
	if (frame->type == ethernet::EtherType::IPV4) {
		if (detail::ipv4_receiver != nullptr) {
			detail::ipv4_receiver(interface, frame->payload);
		}
		return;
	}
	if (frame->type != ethernet::EtherType::ARP) {
		return;
	}
	const auto message = arp::read(frame->payload);
	if (!message) {
		return;
	}
	interface.remember(message->sender_address, message->sender_mac);
	if (!interface.has_address(message->target_address)) {
		return;	// asks for someone else (or a reply)
	}
	if (const auto reply = arp::answer(*message, interface.device().mac_address(), message->target_address)) {
		detail::send_arp(interface, *reply, message->sender_mac);
	}
}

} // namespace netstack::link
