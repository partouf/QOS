// The neighbour table (see neighbours.h)
#include "link/neighbours.h"

#include <cstdint>
#include <optional>

namespace netstack {

Neighbours::Entry *Neighbours::entry_of(const ipv4::Address address)
{
	for (auto &entry : entries_) {
		if (entry.last_used != 0 && entry.address == address) {
			return &entry;
		}
	}
	return nullptr;
}

std::optional<qos::net::MacAddress> Neighbours::find(const ipv4::Address address)
{
	auto *entry = entry_of(address);
	if (entry == nullptr) {
		return std::nullopt;
	}
	entry->last_used = ++clock_;
	return entry->mac;
}

bool Neighbours::has(const ipv4::Address address) const
{
	for (const auto &entry : entries_) {
		if (entry.last_used != 0 && entry.address == address) {
			return true;
		}
	}
	return false;
}

void Neighbours::remember(const ipv4::Address address, const qos::net::MacAddress &mac)
{
	auto *entry = entry_of(address);
	if (entry == nullptr) {
		entry = &entries_[0];	// a free one, else the one used longest ago
		for (auto &candidate : entries_) {
			if (candidate.last_used < entry->last_used) {
				entry = &candidate;
			}
		}
		entry->address = address;
	}
	entry->mac = mac;
	entry->last_used = ++clock_;
}

} // namespace netstack
