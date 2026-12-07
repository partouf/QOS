// The socket table (see sockets.h)
#include "sockets.h"

#include <cstdint>
#include <optional>
#include <vector>

namespace netsockets::sockets::detail {

constexpr std::uint32_t INDEX_BITS = 8;	// CAPACITY fits
constexpr std::uint32_t INDEX_MASK = (1u << INDEX_BITS) - 1;
constexpr std::uint32_t GENERATIONS = 1u << (32 - INDEX_BITS);	// the top value would make Socket::NONE

} // namespace netsockets::sockets::detail

namespace netsockets {

SocketTable::Entry *SocketTable::entry_of(const Socket socket, const std::uint32_t owner)
{
	namespace detail = netsockets::sockets::detail;
	const auto value = static_cast<std::uint32_t>(socket);
	const auto index = value & detail::INDEX_MASK;
	if (socket == Socket::NONE || index >= CAPACITY) {
		return nullptr;
	}
	auto &entry = entries_[index];
	return entry.is_open && entry.owner == owner && entry.generation == value >> detail::INDEX_BITS ? &entry : nullptr;
}

const SocketTable::Entry *SocketTable::entry_of(const Socket socket, const std::uint32_t owner) const
{
	return const_cast<SocketTable *>(this)->entry_of(socket, owner);
}

std::optional<Socket> SocketTable::add(const std::uint32_t owner, const OpenSocket &socket)
{
	namespace detail = netsockets::sockets::detail;
	const qos::SpinLock::Hold hold{lock_};
	for (std::uint32_t index = 0; index < CAPACITY; ++index) {
		auto &entry = entries_[index];
		if (entry.is_open) {
			continue;
		}
		entry.socket = socket;
		entry.owner = owner;
		entry.generation = (entry.generation + 1) % (detail::GENERATIONS - 1);
		entry.is_open = true;
		return static_cast<Socket>(entry.generation << detail::INDEX_BITS | index);
	}
	return std::nullopt;
}

std::optional<OpenSocket> SocketTable::find(const Socket socket, const std::uint32_t owner) const
{
	const qos::SpinLock::Hold hold{lock_};
	const auto *entry = entry_of(socket, owner);
	if (entry == nullptr) {
		return std::nullopt;
	}
	return entry->socket;
}

std::optional<netstack::Binding> SocketTable::remove(const Socket socket, const std::uint32_t owner)
{
	const qos::SpinLock::Hold hold{lock_};
	auto *entry = entry_of(socket, owner);
	if (entry == nullptr) {
		return std::nullopt;
	}
	entry->is_open = false;
	return entry->socket.binding;
}

std::vector<netstack::Binding> SocketTable::remove_all(const std::uint32_t owner)
{
	std::vector<netstack::Binding> bindings;
	bindings.reserve(CAPACITY);	// no allocation under the lock
	const qos::SpinLock::Hold hold{lock_};
	for (auto &entry : entries_) {
		if (entry.is_open && entry.owner == owner) {
			entry.is_open = false;
			bindings.push_back(entry.socket.binding);
		}
	}
	return bindings;
}

} // namespace netsockets
