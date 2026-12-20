#pragma once

// The bound UDP ports, and what each has received: a binding is a local
// address (or any: every address of every interface), a port and
// optionally one remote endpoint (a client: only datagrams from there). A
// port bound to any address is taken on all of them. A received datagram
// goes to a binding of its destination port whose address is the one it
// was sent to (for a broadcast: an address of the interface it came in
// on) or any, one that names its sender before one that takes anyone;
// each binding keeps up to QUEUE_LIMIT
// datagrams (copied: the card reuses its buffers), more are dropped. They
// are kept in a ring of QUEUE_LIMIT slots of SLOT_PAYLOAD bytes each, made
// when the port is bound and freed when it is unbound: receiving and
// taking allocate nothing (take copies straight into the reader's buffer).
// A binding's number holds its entry and a generation, so an old number
// never reaches the next binding in its entry. One lock, held only to
// search and change the table and its rings.

#include "link/ethernet.h"
#include "link/interface.h"
#include "ip/ipv4.h"
#include "calls/port_allocator.h"
#include "ip/udp.h"
#include "qos/modules/netstack.h"
#include "qos/spinlock.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace netstack {

// What take() copied: where the datagram came from and went, its size
struct TakenDatagram {
	udp::Endpoint source;
	ipv4::Address local;		// the address it was sent to
	std::uint32_t size;		// the bytes copied
	bool is_truncated;		// the buffer was smaller than the payload
};

class Ports {
public:
	static constexpr std::uint32_t CAPACITY = 32;
	static constexpr std::uint32_t QUEUE_LIMIT = 16;
	// The largest payload a received datagram can have: fragments are
	// dropped (ipv4.cpp), so one Ethernet frame holds it all
	static constexpr std::uint32_t SLOT_PAYLOAD = ethernet::MAX_PAYLOAD - ipv4::HEADER_SIZE - udp::HEADER_SIZE;

	// A new binding (local_address: nothing for any); nothing if the port
	// is taken (or no free port is left), the table is full or there is no
	// memory for its ring
	[[nodiscard]] std::optional<Binding> bind(std::optional<ipv4::Address> local_address, udp::Port local_port,
		const std::optional<udp::Endpoint> &remote);

	bool unbind(Binding binding);

	struct Bound {
		std::optional<ipv4::Address> address;	// nothing: any
		udp::Port port;
	};
	[[nodiscard]] std::optional<Bound> find(Binding binding) const;

	// Queue a datagram received on interface for its binding; false if no
	// binding takes it or its ring is full
	bool deliver(const Interface &interface, const udp::Datagram &datagram);

	// The binding's oldest datagram, out of its ring, its payload copied into
	// out (as much as fits); nothing if none is waiting (or it isn't a
	// binding)
	[[nodiscard]] std::optional<TakenDatagram> take(Binding binding, std::span<std::byte> out);
	// Whether take() would give something now, or the binding is gone
	[[nodiscard]] bool can_take(Binding binding) const;

private:
	struct Slot {
		udp::Endpoint source;
		ipv4::Address local;
		std::uint32_t size;
		std::byte payload[SLOT_PAYLOAD];
	};

	struct Entry {
		std::optional<ipv4::Address> address;	// nothing: any
		udp::Port port;
		std::optional<udp::Endpoint> remote;
		Slot *ring = nullptr;		// QUEUE_LIMIT slots while bound
		std::uint32_t oldest = 0;	// the ring's oldest slot
		std::uint32_t waiting = 0;	// slots holding a datagram
		std::uint32_t generation = 0;
		bool is_bound = false;
	};

	Entry *entry_of(Binding binding);
	const Entry *entry_of(Binding binding) const;
	bool is_taken(std::optional<ipv4::Address> address, udp::Port port) const;
	udp::Port free_port(std::optional<ipv4::Address> address, std::uint32_t start) const;

	Entry entries_[CAPACITY]{};
	mutable qos::SpinLock lock_;
};

} // namespace netstack
