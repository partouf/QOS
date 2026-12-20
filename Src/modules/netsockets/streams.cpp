// The table of stream sockets and listeners (see streams.h)
#include "streams.h"

#include <cstdint>
#include <new>
#include <optional>
#include <vector>

namespace netsockets::streams::detail {

constexpr std::uint32_t INDEX_BITS = 16;	// StreamTable::MAX_ENTRIES
constexpr std::uint32_t INDEX_MASK = (1u << INDEX_BITS) - 1;
constexpr std::uint32_t GENERATIONS = 1u << (32 - INDEX_BITS);	// the top value would make NONE

} // namespace netsockets::streams::detail

namespace netsockets {

StreamTable::Entry *StreamTable::entry_of(const std::uint32_t number, const std::uint32_t owner, const Kind kind)
{
	namespace detail = netsockets::streams::detail;
	const auto index = number & detail::INDEX_MASK;
	if (index >= count_) {
		return nullptr;
	}
	auto &entry = at(index);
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
	std::uint32_t index = 0;
	while (index < count_ && at(index).is_open) {
		++index;
	}
	if (index == count_) {	// every entry is open: one more block
		auto *block = count_ < MAX_ENTRIES ? new (std::nothrow) Entry[BLOCK]{} : nullptr;
		if (block == nullptr) {
			return std::nullopt;
		}
		blocks_[count_ / BLOCK] = block;
		count_ += BLOCK;
	}
	{
		auto &entry = at(index);
		entry.kind = kind;
		entry.netstack_number = netstack_number;
		entry.owner = owner;
		entry.generation = (entry.generation + 1) % (detail::GENERATIONS - 1);
		entry.is_open = true;
		return entry.generation << detail::INDEX_BITS | index;
	}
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
	taken.reserve(MAX_ENTRIES / 64);	// mostly no allocation under the lock (one with more is possible)
	const qos::SpinLock::Hold hold{lock_};
	for (std::uint32_t index = 0; index < count_; ++index) {
		auto &entry = at(index);
		if (entry.is_open && entry.owner == owner) {
			entry.is_open = false;
			taken.push_back({entry.kind, entry.netstack_number});
		}
	}
	return taken;
}

} // namespace netsockets
