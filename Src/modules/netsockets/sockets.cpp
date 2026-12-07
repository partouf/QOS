// The socket table (see sockets.h)
#include "sockets.h"

#include <cstdint>
#include <cstring>
#include <optional>
#include <string_view>

namespace netsockets::sockets::detail {

constexpr std::uint32_t INDEX_BITS = 8;	// CAPACITY fits
constexpr std::uint32_t INDEX_MASK = (1u << INDEX_BITS) - 1;
constexpr std::uint32_t GENERATIONS = 1u << (32 - INDEX_BITS);	// the top value would make Socket::NONE

Socket socket_of(const std::uint32_t index, const std::uint32_t generation)
{
	return static_cast<Socket>(generation << INDEX_BITS | index);
}

std::uint32_t index_of(const Socket socket)
{
	return static_cast<std::uint32_t>(socket) & INDEX_MASK;
}

std::uint32_t generation_of(const Socket socket)
{
	return static_cast<std::uint32_t>(socket) >> INDEX_BITS;
}

} // namespace netsockets::sockets::detail

namespace netsockets {

SocketTable::Entry *SocketTable::entry_of(const Socket socket, const std::uint32_t owner)
{
	namespace detail = netsockets::sockets::detail;
	const auto index = detail::index_of(socket);
	if (socket == Socket::NONE || index >= CAPACITY) {
		return nullptr;
	}
	auto &entry = entries_[index];
	return entry.is_open && entry.owner == owner && entry.generation == detail::generation_of(socket) ? &entry : nullptr;
}

const SocketTable::Entry *SocketTable::entry_of(const Socket socket, const std::uint32_t owner) const
{
	return const_cast<SocketTable *>(this)->entry_of(socket, owner);
}

bool SocketTable::is_port_taken(const std::string_view driver, const std::uint32_t device, const std::uint16_t port) const
{
	for (const auto &entry : entries_) {
		if (entry.is_open && entry.socket.local_port == port && entry.socket.device == device
			&& entry.socket.driver_view() == driver) {
			return true;
		}
	}
	return false;
}

std::uint16_t SocketTable::free_port(const std::string_view driver, const std::uint32_t device)
{
	// at most CAPACITY sockets: one of the next CAPACITY + 1 ports is free
	for (std::uint32_t tries = 0; tries <= CAPACITY; ++tries) {
		const auto port = next_free_port_;
		next_free_port_ = next_free_port_ == 0xFFFF ? FIRST_FREE_PORT : static_cast<std::uint16_t>(next_free_port_ + 1);
		if (!is_port_taken(driver, device, port)) {
			return port;
		}
	}
	return 0;
}

std::optional<Socket> SocketTable::open(const std::uint32_t owner, const std::string_view driver, const ClientSetup &setup)
{
	namespace detail = netsockets::sockets::detail;
	if (driver.empty() || driver.size() > MAX_DRIVER_NAME) {
		return std::nullopt;
	}
	const qos::SpinLock::Hold hold{lock_};
	if (setup.local_port != 0 && is_port_taken(driver, setup.device, setup.local_port)) {
		return std::nullopt;
	}
	for (std::uint32_t index = 0; index < CAPACITY; ++index) {
		auto &entry = entries_[index];
		if (entry.is_open) {
			continue;
		}
		const auto port = setup.local_port != 0 ? setup.local_port : free_port(driver, setup.device);
		if (port == 0) {
			return std::nullopt;
		}
		entry.socket = ClientSocket{};
		memcpy(entry.socket.driver, driver.data(), driver.size());
		entry.socket.driver_length = driver.size();
		entry.socket.device = setup.device;
		entry.socket.local_port = port;
		entry.socket.remote = setup.remote;
		entry.owner = owner;
		entry.generation = (entry.generation + 1) % (detail::GENERATIONS - 1);
		entry.is_open = true;
		return detail::socket_of(index, entry.generation);
	}
	return std::nullopt;
}

std::optional<ClientSocket> SocketTable::find(const Socket socket, const std::uint32_t owner) const
{
	const qos::SpinLock::Hold hold{lock_};
	const auto *entry = entry_of(socket, owner);
	if (entry == nullptr) {
		return std::nullopt;
	}
	return entry->socket;
}

bool SocketTable::close(const Socket socket, const std::uint32_t owner)
{
	const qos::SpinLock::Hold hold{lock_};
	auto *entry = entry_of(socket, owner);
	if (entry == nullptr) {
		return false;
	}
	entry->is_open = false;
	return true;
}

void SocketTable::close_all(const std::uint32_t owner)
{
	const qos::SpinLock::Hold hold{lock_};
	for (auto &entry : entries_) {
		if (entry.is_open && entry.owner == owner) {
			entry.is_open = false;
		}
	}
}

} // namespace netsockets
