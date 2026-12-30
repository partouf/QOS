#pragma once

// The receive path above the link: an IPv4 packet that arrived on an
// interface, checked and read (ipv4, udp, tcp_segment): a UDP datagram for
// this host goes to the binding of its port (ports.h), a TCP segment sent
// to one of the interface's own addresses (never a broadcast) to the TCP
// table, which may queue a reset but sends nothing itself. A packet sent to
// one of the interface's addresses from its own network also teaches the
// interface its sender's MAC address (so answering needs no ARP). A ping
// (an ICMP echo request, icmp.h) to one of those addresses is answered
// (echo_replies.h); no other ICMP. Anything else (other protocols, packets
// for other hosts, broken ones) is dropped. Receiving never sends (Docs/Tcp.md, "Receiving,
// sending and polling"): it only changes state.

#include "ip/echo_replies.h"
#include "ip/echo_requests.h"
#include "link/interface.h"
#include "calls/ports.h"
#include "tcp/tcp_table.h"
#include "qos/net/network_device.h"

#include <cstddef>
#include <span>

namespace netstack::deliver {

void ipv4_packet(Ports &ports, TcpTable &tcp, EchoReplies &echo_replies, EchoRequests &echo_requests, Interface &interface,
	const qos::net::MacAddress &source_mac, std::span<const std::byte> packet);

} // namespace netstack::deliver
