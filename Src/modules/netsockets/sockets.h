#pragma once

// The socket table: who owns which client socket, on which device, between
// which ports. A socket's number holds its entry and a generation (counted
// up when the entry is reused), so a closed socket's number never reaches
// the next socket in its entry. The table has a lock, held only to search
// and change entries; a socket's settings are copied out for sending.

#include "qos/modules/netsockets.h"
#include "qos/spinlock.h"

#include <cstdint>
#include <optional>
#include <string_view>

namespace netsockets {

constexpr std::uint32_t MAX_DRIVER_NAME = 15;

// A client socket as sending needs it
struct ClientSocket {
	char driver[MAX_DRIVER_NAME]{};
	std::uint32_t driver_length = 0;
	std::uint32_t device = 0;
	std::uint16_t local_port = 0;
	Endpoint remote{};

	std::string_view driver_view() const { return {driver, driver_length}; }
};

class SocketTable {
public:
	static constexpr std::uint32_t CAPACITY = 32;
	static constexpr std::uint16_t FIRST_FREE_PORT = 49152;	// IANA's dynamic ports

	// A new client socket of owner's; nothing if the driver name is too
	// long, the local port is taken on that device or the table is full
	[[nodiscard]] std::optional<Socket> open(std::uint32_t owner, std::string_view driver, const ClientSetup &setup);

	// A copy of owner's socket; nothing if it isn't one
	[[nodiscard]] std::optional<ClientSocket> find(Socket socket, std::uint32_t owner) const;

	bool close(Socket socket, std::uint32_t owner);

	// Close every socket of owner's
	void close_all(std::uint32_t owner);

private:
	struct Entry {
		ClientSocket socket;
		std::uint32_t owner = 0;
		std::uint32_t generation = 0;
		bool is_open = false;
	};

	Entry *entry_of(Socket socket, std::uint32_t owner);
	const Entry *entry_of(Socket socket, std::uint32_t owner) const;
	bool is_port_taken(std::string_view driver, std::uint32_t device, std::uint16_t port) const;
	std::uint16_t free_port(std::string_view driver, std::uint32_t device);

	Entry entries_[CAPACITY]{};
	std::uint16_t next_free_port_ = FIRST_FREE_PORT;
	mutable qos::SpinLock lock_;
};

} // namespace netsockets
