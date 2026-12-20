// The link layer (see link.h)
#include "link/link.h"
#include "link/arp.h"
#include "link/ethernet.h"
#include "polling.h"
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

// Handle one received frame: ARP (remember the sender, answer requests for
// the interface's addresses), IPv4 to the receiver; anything else is dropped
void receive(Interface &interface, const std::span<const std::byte> bytes)
{
	const auto frame = ethernet::read(bytes);
	if (!frame) {
		return;
	}
	if (frame->type == ethernet::EtherType::IPV4) {
		if (ipv4_receiver != nullptr) {
			ipv4_receiver(interface, frame->source, frame->payload);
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
		send_arp(interface, *reply, message->sender_mac);
	}
}

// Read one frame from the interface's device and handle it; whether there
// was one
bool poll(Interface &interface)
{
	Frame received;
	const auto size = interface.device().receive(received);
	if (size == 0) {
		return false;
	}
	receive(interface, std::span{received}.first(size));
	return true;
}

} // namespace netstack::link::detail

namespace netstack::link {

std::optional<qos::net::MacAddress> known_neighbour(Interface &interface, const ipv4::Address next_hop)
{
	if (next_hop == ipv4::BROADCAST) {
		return qos::net::BROADCAST_MAC;
	}
	return interface.neighbour(next_hop);
}

void ask_neighbour(Interface &interface, const ipv4::Address next_hop)
{
	if (const auto source = interface.source_for(next_hop)) {
		netstack::link::detail::send_arp(interface, arp::request(interface.device().mac_address(), *source, next_hop),
			qos::net::BROADCAST_MAC);
	}
}

std::optional<qos::net::MacAddress> resolve(Interface &interface, const ipv4::Address next_hop)
{
	namespace detail = netstack::link::detail;
	if (const auto mac = known_neighbour(interface, next_hop)) {
		return mac;
	}
	const auto source = interface.source_for(next_hop);
	if (!source) {
		return std::nullopt;
	}
	const auto request = arp::request(interface.device().mac_address(), *source, next_hop);
	polling::note_traffic();
	const auto start = uptime::milliseconds();
	auto last_request = start;
	if (!detail::send_arp(interface, request, qos::net::BROADCAST_MAC)) {
		return std::nullopt;
	}
	while (uptime::milliseconds() - start < ARP_TIMEOUT) {
		drain(interface);	// or another processor drains it: the table learns either way
		if (const auto mac = interface.neighbour(next_hop)) {
			return mac;
		}
		if (uptime::milliseconds() - last_request >= ARP_RETRY) {
			detail::send_arp(interface, request, qos::net::BROADCAST_MAC);
			last_request = uptime::milliseconds();
		}
		polling::rest(start);
	}
	return std::nullopt;
}

SendResult send_ipv4(Interface &interface, const std::span<std::byte> frame, const ipv4::Address next_hop)
{
	const auto mac = resolve(interface, next_hop);
	if (!mac) {
		return SendResult::NO_NEIGHBOUR;
	}
	return send_ipv4_to(interface, frame, *mac);
}

SendResult send_ipv4_to(Interface &interface, const std::span<std::byte> frame, const qos::net::MacAddress &mac)
{
	polling::note_traffic();	// an answer may come
	if (!ethernet::write_header(frame, {.destination = mac, .source = interface.device().mac_address(),
		.type = ethernet::EtherType::IPV4})) {
		return SendResult::TOO_BIG;
	}
	return interface.device().send(frame) ? SendResult::SENT : SendResult::DEVICE_REFUSED;
}

void set_ipv4_receiver(const Ipv4Receiver receiver)
{
	netstack::link::detail::ipv4_receiver = receiver;
}

bool drain(Interface &interface)
{
	if (!interface.try_begin_draining()) {
		return false;
	}
	std::uint32_t count = 0;
	while (count < MAX_DRAIN && netstack::link::detail::poll(interface)) {
		++count;
	}
	interface.end_draining();
	return count > 0;
}

} // namespace netstack::link
