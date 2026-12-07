#pragma once

// The UDP ports bound on the interfaces, and what each has received: a
// binding is an interface, a local port and optionally one remote endpoint
// (a client: only datagrams from there). A received datagram goes to the
// binding of its interface and destination port, one that names its sender
// before one that takes anyone; each binding keeps up to QUEUE_LIMIT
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
	std::vector<std::byte> payload;
};

class Ports {
public:
	static constexpr std::uint32_t CAPACITY = 32;
	static constexpr std::uint32_t QUEUE_LIMIT = 16;
	static constexpr std::uint16_t FIRST_FREE_PORT = 49152;	// IANA's dynamic ports

	// A new binding; nothing if the port is taken on that interface (or no
	// free port is left) or the table is full
	[[nodiscard]] std::optional<Binding> bind(Interface &interface, udp::Port local_port,
		const std::optional<udp::Endpoint> &remote);

	bool unbind(Binding binding);

	struct Bound {
		Interface *interface;
		udp::Port port;
	};
	[[nodiscard]] std::optional<Bound> find(Binding binding) const;

	// Queue a datagram received on interface for its binding; false if no
	// binding takes it or its queue is full
	bool deliver(Interface &interface, const udp::Datagram &datagram);

	// The binding's oldest datagram, out of its queue; nothing if none is
	// waiting (or it isn't a binding)
	[[nodiscard]] std::optional<ReceivedDatagram> take(Binding binding);

private:
	struct Entry {
		Interface *interface = nullptr;
		udp::Port port;
		std::optional<udp::Endpoint> remote;
		std::deque<ReceivedDatagram> received;
		std::uint32_t generation = 0;
		bool is_bound = false;
	};

	Entry *entry_of(Binding binding);
	const Entry *entry_of(Binding binding) const;
	bool is_taken(const Interface &interface, udp::Port port) const;
	udp::Port free_port(const Interface &interface);

	Entry entries_[CAPACITY]{};
	std::uint16_t next_free_port_ = FIRST_FREE_PORT;
	mutable qos::SpinLock lock_;
};

} // namespace netstack
