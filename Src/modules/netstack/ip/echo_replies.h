#pragma once

// The answers to pings that wait to be sent: receiving never sends
// (Docs/Tcp.md), so deliver puts them here and step() (polling.h) sends
// them. A few at most: what doesn't fit is dropped, as any network may, so
// a flood of pings costs no more than that.

#include "link/interface.h"
#include "ip/ipv4.h"
#include "qos/spinlock.h"
#include "qos/net/network_device.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace netstack {

class EchoReplies {
public:
	// The answer to packet (icmp::is_echo_request), which came in on
	// interface from source: back to that MAC address, so it needs no ARP
	void add(Interface &interface, const qos::net::MacAddress &source, const ipv4::Packet &packet);

	// Send those that wait
	void flush();

private:
	struct Reply {
		Interface *interface;
		qos::net::MacAddress destination;
		std::uint32_t size;	// of the frame
		std::array<std::byte, qos::net::MAX_FRAME> frame;
	};
	static constexpr std::uint32_t MOST = 4;

	bool take_last(Reply &reply);

	qos::SpinLock lock_;
	std::uint32_t count_ = 0;
	std::array<Reply, MOST> replies_{};
};

} // namespace netstack
