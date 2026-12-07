#pragma once

// The bound UDP ports, and what each has received: a binding is a local
// address (or any: every address of every interface), a port and
// optionally one remote endpoint (a client: only datagrams from there). A
// port bound to any address is taken on all of them. A received datagram
// goes to a binding of its destination port whose address is the one it
// was sent to (for a broadcast: an address of the interface it came in
// on) or any, one that names its sender before one that takes anyone;
// each binding keeps up to QUEUE_LIMIT
// datagrams (copied: the card reuses its buffers), more are dropped. A
// binding's number holds its entry and a generation, so an old number
// never reaches the next binding in its entry. One lock, held only to
// search and change the table and its queues.

#include "interface.h"
#include "udp.h"
#include "qos/modules/netstack.h"
#include "qos/spinlock.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <vector>

namespace netstack {

struct ReceivedDatagram {
	udp::Endpoint source;
	ipv4::Address local;	// the address it was sent to
	std::vector<std::byte> payload;
};

class Ports {
public:
	static constexpr std::uint32_t CAPACITY = 32;
	static constexpr std::uint32_t QUEUE_LIMIT = 16;
	static constexpr std::uint16_t FIRST_FREE_PORT = 49152;	// IANA's dynamic ports

	// A new binding (local_address: nothing for any); nothing if the port
	// is taken (or no free port is left) or the table is full
	[[nodiscard]] std::optional<Binding> bind(std::optional<ipv4::Address> local_address, udp::Port local_port,
		const std::optional<udp::Endpoint> &remote);

	bool unbind(Binding binding);

	struct Bound {
		std::optional<ipv4::Address> address;	// nothing: any
		udp::Port port;
	};
	[[nodiscard]] std::optional<Bound> find(Binding binding) const;

	// Queue a datagram received on interface for its binding; false if no
	// binding takes it or its queue is full
	bool deliver(const Interface &interface, const udp::Datagram &datagram);

	// The binding's oldest datagram, out of its queue; nothing if none is
	// waiting (or it isn't a binding)
	[[nodiscard]] std::optional<ReceivedDatagram> take(Binding binding);

private:
	struct Entry {
		std::optional<ipv4::Address> address;	// nothing: any
		udp::Port port;
		std::optional<udp::Endpoint> remote;
		std::deque<ReceivedDatagram> received;
		std::uint32_t generation = 0;
		bool is_bound = false;
	};

	Entry *entry_of(Binding binding);
	const Entry *entry_of(Binding binding) const;
	bool is_taken(std::optional<ipv4::Address> address, udp::Port port) const;
	udp::Port free_port(std::optional<ipv4::Address> address);

	Entry entries_[CAPACITY]{};
	std::uint16_t next_free_port_ = FIRST_FREE_PORT;
	mutable qos::SpinLock lock_;
};

} // namespace netstack
