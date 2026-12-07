// The table of stream sockets and listeners (see streams.h)
#include "streams.h"

#include <cstdint>
#include <optional>
#include <vector>

namespace netsockets::streams::detail {

constexpr std::uint32_t INDEX_BITS = 8;	// CAPACITY fits
constexpr std::uint32_t INDEX_MASK = (1u << INDEX_BITS) - 1;
constexpr std::uint32_t GENERATIONS = 1u << (32 - INDEX_BITS);	// the top value would make NONE

} // namespace netsockets::streams::detail

namespace netsockets {

StreamTable::Entry *StreamTable::entry_of(const std::uint32_t number, const std::uint32_t owner, const Kind kind)
{
	namespace detail = netsockets::streams::detail;
	const auto index = number & detail::INDEX_MASK;
	if (index >= CAPACITY) {
		return nullptr;
	}
	auto &entry = entries_[index];
	return entry.is_open && entry.owner == owner && entry.kind == kind && entry.generation == number >> detail::INDEX_BITS
		? &entry : nullptr;
}

const StreamTable::Entry *StreamTable::entry_of(const std::uint32_t number, const std::uint32_t owner,
	const Kind kind) const
{
	return const_cast<StreamTable *>(this)->entry_of(number, owner, kind);
}

std::optional<std::uint32_t> StreamTable::add(const std::uint32_t owner, const Kind kind,
	const std::uint32_t netstack_number)
{
	namespace detail = netsockets::streams::detail;
	const qos::SpinLock::Hold hold{lock_};
	for (std::uint32_t index = 0; index < CAPACITY; ++index) {
		auto &entry = entries_[index];
		if (entry.is_open) {
			continue;
		}
		entry.kind = kind;
		entry.netstack_number = netstack_number;
		entry.owner = owner;
		entry.generation = (entry.generation + 1) % (detail::GENERATIONS - 1);
		entry.is_open = true;
		return entry.generation << detail::INDEX_BITS | index;
	}
	return std::nullopt;
}

std::optional<std::uint32_t> StreamTable::find(const std::uint32_t number, const std::uint32_t owner,
	const Kind kind) const
{
	const qos::SpinLock::Hold hold{lock_};
	const auto *entry = entry_of(number, owner, kind);
	if (entry == nullptr) {
		return std::nullopt;
	}
	return entry->netstack_number;
}

std::optional<std::uint32_t> StreamTable::remove(const std::uint32_t number, const std::uint32_t owner, const Kind kind)
{
	const qos::SpinLock::Hold hold{lock_};
	auto *entry = entry_of(number, owner, kind);
	if (entry == nullptr) {
		return std::nullopt;
	}
	entry->is_open = false;
	return entry->netstack_number;
}

std::vector<StreamTable::Taken> StreamTable::remove_all(const std::uint32_t owner)
{
	std::vector<Taken> taken;
	taken.reserve(CAPACITY);	// no allocation under the lock
	const qos::SpinLock::Hold hold{lock_};
	for (auto &entry : entries_) {
		if (entry.is_open && entry.owner == owner) {
			entry.is_open = false;
			taken.push_back({entry.kind, entry.netstack_number});
		}
	}
	return taken;
}

} // namespace netsockets
