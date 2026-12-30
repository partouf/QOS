// The receive path above the link (see deliver.h)
#include "deliver.h"
#include "ip/icmp.h"
#include "ip/ipv4.h"
#include "polling.h"
#include "tcp/tcp_segment.h"
#include "ip/udp.h"
#include "qos/modules/uptime.h"

#include <cstddef>
#include <optional>
#include <span>

namespace netstack::deliver {

void ipv4_packet(Ports &ports, TcpTable &tcp, EchoReplies &echo_replies, EchoRequests &echo_requests, Interface &interface,
	const qos::net::MacAddress &source_mac, const std::span<const std::byte> bytes)
{
	const auto packet = ipv4::read(bytes);
	if (!packet || !interface.is_addressed_to(packet->destination)) {
		return;
	}
	const bool is_unicast = interface.has_address(packet->destination);
	if (is_unicast && packet->source != ipv4::ANY && packet->source != ipv4::BROADCAST
		&& interface.is_on_link(packet->source)) {
		interface.remember(packet->source, source_mac);
	}
	if (is_unicast) {
		polling::note_traffic();
	}
	if (packet->protocol == ipv4::Protocol::TCP) {
		if (!is_unicast) {
			return;	// no reply of any kind to a broadcast
		}
		if (const auto segment = tcp::read(*packet)) {
			tcp.receive(interface, *segment, uptime::milliseconds());
		}
		return;
	}
	if (packet->protocol == ipv4::Protocol::ICMP) {
		if (is_unicast && packet->source != ipv4::ANY && packet->source != ipv4::BROADCAST
			&& icmp::is_echo_request(*packet)) {
			echo_replies.add(interface, source_mac, *packet);
		} else if (const auto sequence = is_unicast ? icmp::answered_sequence(*packet) : std::nullopt) {
			echo_requests.note_answer(packet->source, *sequence);
		}
		return;
	}
	const auto datagram = udp::read(*packet);
	if (!datagram) {
		return;
	}
	ports.deliver(interface, *datagram);
}

} // namespace netstack::deliver
