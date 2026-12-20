// The bound ports and their queues (see ports.h)
#include "calls/ports.h"
#include "calls/waiters.h"

#include "qos/memory.h"

#include <cstddef>
#include <cstdint>
#include <new>
#include <optional>
#include <span>

namespace netstack::ports::detail {

constexpr std::uint32_t INDEX_BITS = 8;	// CAPACITY fits
constexpr std::uint32_t INDEX_MASK = (1u << INDEX_BITS) - 1;
constexpr std::uint32_t GENERATIONS = 1u << (32 - INDEX_BITS);	// the top value would make Binding::NONE

Binding binding_of(const std::uint32_t index, const std::uint32_t generation)
{
	return static_cast<Binding>(generation << INDEX_BITS | index);
}

} // namespace netstack::ports::detail

namespace netstack {

Ports::Entry *Ports::entry_of(const Binding binding)
{
	namespace detail = netstack::ports::detail;
	const auto value = static_cast<std::uint32_t>(binding);
	const auto index = value & detail::INDEX_MASK;
	if (binding == Binding::NONE || index >= CAPACITY) {
		return nullptr;
	}
	auto &entry = entries_[index];
	return entry.is_bound && entry.generation == value >> detail::INDEX_BITS ? &entry : nullptr;
}

const Ports::Entry *Ports::entry_of(const Binding binding) const
{
	return const_cast<Ports *>(this)->entry_of(binding);
}

bool Ports::is_taken(const std::optional<ipv4::Address> address, const udp::Port port) const
{
	for (const auto &entry : entries_) {
		if (entry.is_bound && entry.port == port && (!address || !entry.address || *entry.address == *address)) {
			return true;
		}
	}
	return false;
}

udp::Port Ports::free_port(const std::optional<ipv4::Address> address, const std::uint32_t start) const
{
	// at most CAPACITY bindings: one of the next CAPACITY + 1 ports is free
	return udp::Port{port_allocator::next([&](const std::uint16_t port) { return is_taken(address, udp::Port{port}); },
		CAPACITY + 1, start)};
}

std::optional<Binding> Ports::bind(const std::optional<ipv4::Address> local_address, const udp::Port local_port,
	const std::optional<udp::Endpoint> &remote)
{
	namespace detail = netstack::ports::detail;
	auto *ring = new (std::nothrow) Slot[QUEUE_LIMIT];	// before the lock: the heap has its own
	if (ring == nullptr) {
		return std::nullopt;
	}
	const auto start = local_port == udp::Port{0} ? port_allocator::random_start() : 0;
	{
		const qos::SpinLock::Hold hold{lock_};
		if (local_port == udp::Port{0} || !is_taken(local_address, local_port)) {
			for (std::uint32_t index = 0; index < CAPACITY; ++index) {
				auto &entry = entries_[index];
				if (entry.is_bound) {
					continue;
				}
				const auto port = local_port != udp::Port{0} ? local_port : free_port(local_address, start);
				if (port == udp::Port{0}) {
					break;
				}
				entry.address = local_address;
				entry.port = port;
				entry.remote = remote;
				entry.ring = ring;
				entry.oldest = 0;
				entry.waiting = 0;
				entry.generation = (entry.generation + 1) % (detail::GENERATIONS - 1);
				entry.is_bound = true;
				return detail::binding_of(index, entry.generation);
			}
		}
	}
	delete[] ring;
	return std::nullopt;
}

bool Ports::unbind(const Binding binding)
{
	Slot *ring = nullptr;	// freed after the lock
	{
		const qos::SpinLock::Hold hold{lock_};
		auto *entry = entry_of(binding);
		if (entry == nullptr) {
			return false;
		}
		entry->is_bound = false;
		ring = entry->ring;
		entry->ring = nullptr;
		entry->waiting = 0;
	}
	delete[] ring;
	waiters::changed(waiters::of(binding));	// a flow waiting on it gives up
	return true;
}

std::optional<Ports::Bound> Ports::find(const Binding binding) const
{
	const qos::SpinLock::Hold hold{lock_};
	const auto *entry = entry_of(binding);
	if (entry == nullptr) {
		return std::nullopt;
	}
	return Bound{entry->address, entry->port};
}

bool Ports::deliver(const Interface &interface, const udp::Datagram &datagram)
{
	const auto destination = datagram.destination.address;
	// sent to an address of the interface, or a broadcast (then any of its addresses takes it)
	const bool is_broadcast = !interface.has_address(destination);
	if (datagram.payload.size() > SLOT_PAYLOAD) {
		return false;	// can't be: one frame holds it (see SLOT_PAYLOAD)
	}
	const qos::SpinLock::Hold hold{lock_};
	Entry *target = nullptr;
	for (auto &entry : entries_) {
		if (!entry.is_bound || entry.port != datagram.destination.port) {
			continue;
		}
		const bool takes_address = !entry.address || *entry.address == destination
			|| (is_broadcast && interface.has_address(*entry.address));
		if (!takes_address) {
			continue;
		}
		if (entry.remote) {
			if (*entry.remote == datagram.source) {
				target = &entry;	// names this sender: it wins
				break;
			}
		} else if (target == nullptr) {
			target = &entry;
		}
	}
	if (target == nullptr || target->waiting >= QUEUE_LIMIT) {
		return false;
	}
	auto &slot = target->ring[(target->oldest + target->waiting) % QUEUE_LIMIT];
	slot.source = datagram.source;
	slot.local = destination;
	slot.size = static_cast<std::uint32_t>(datagram.payload.size());
	memcpy(slot.payload, datagram.payload.data(), datagram.payload.size());
	++target->waiting;
	waiters::changed(waiters::of(netstack::ports::detail::binding_of(static_cast<std::uint32_t>(target - entries_), target->generation)));
	return true;
}

bool Ports::can_take(const Binding binding) const
{
	const qos::SpinLock::Hold hold{lock_};
	const auto *entry = entry_of(binding);
	return entry == nullptr || entry->waiting != 0;
}

std::optional<TakenDatagram> Ports::take(const Binding binding, const std::span<std::byte> out)
{
	const qos::SpinLock::Hold hold{lock_};
	auto *entry = entry_of(binding);
	if (entry == nullptr || entry->waiting == 0) {
		return std::nullopt;
	}
	const auto &slot = entry->ring[entry->oldest];
	const std::uint32_t copied = slot.size < out.size() ? slot.size : static_cast<std::uint32_t>(out.size());
	memcpy(out.data(), slot.payload, copied);
	entry->oldest = (entry->oldest + 1) % QUEUE_LIMIT;
	--entry->waiting;
	return TakenDatagram{.source = slot.source, .local = slot.local, .size = copied, .is_truncated = copied < slot.size};
}

} // namespace netstack
