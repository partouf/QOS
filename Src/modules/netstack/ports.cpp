// The bound ports and their queues (see ports.h)
#include "ports.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>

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

udp::Port Ports::free_port(const std::optional<ipv4::Address> address)
{
	// at most CAPACITY bindings: one of the next CAPACITY + 1 ports is free
	for (std::uint32_t tries = 0; tries <= CAPACITY; ++tries) {
		const udp::Port port{next_free_port_};
		next_free_port_ = next_free_port_ == 0xFFFF ? FIRST_FREE_PORT : static_cast<std::uint16_t>(next_free_port_ + 1);
		if (!is_taken(address, port)) {
			return port;
		}
	}
	return udp::Port{0};
}

std::optional<Binding> Ports::bind(const std::optional<ipv4::Address> local_address, const udp::Port local_port,
	const std::optional<udp::Endpoint> &remote)
{
	namespace detail = netstack::ports::detail;
	const qos::SpinLock::Hold hold{lock_};
	if (local_port != udp::Port{0} && is_taken(local_address, local_port)) {
		return std::nullopt;
	}
	for (std::uint32_t index = 0; index < CAPACITY; ++index) {
		auto &entry = entries_[index];
		if (entry.is_bound) {
			continue;
		}
		const auto port = local_port != udp::Port{0} ? local_port : free_port(local_address);
		if (port == udp::Port{0}) {
			return std::nullopt;
		}
		entry.address = local_address;
		entry.port = port;
		entry.remote = remote;
		entry.received.clear();
		entry.generation = (entry.generation + 1) % (detail::GENERATIONS - 1);
		entry.is_bound = true;
		return detail::binding_of(index, entry.generation);
	}
	return std::nullopt;
}

bool Ports::unbind(const Binding binding)
{
	std::deque<ReceivedDatagram> dropped;	// freed after the lock
	const qos::SpinLock::Hold hold{lock_};
	auto *entry = entry_of(binding);
	if (entry == nullptr) {
		return false;
	}
	entry->is_bound = false;
	dropped.swap(entry->received);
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
	if (target == nullptr || target->received.size() >= QUEUE_LIMIT) {
		return false;
	}
	target->received.push_back(ReceivedDatagram{datagram.source, destination,
		std::vector<std::byte>(datagram.payload.begin(), datagram.payload.end())});
	return true;
}

std::optional<ReceivedDatagram> Ports::take(const Binding binding)
{
	const qos::SpinLock::Hold hold{lock_};
	auto *entry = entry_of(binding);
	if (entry == nullptr || entry->received.empty()) {
		return std::nullopt;
	}
	auto oldest = std::move(entry->received.front());
	entry->received.pop_front();
	return oldest;
}

} // namespace netstack
