#pragma once

// The socket table: who owns which socket, its binding in netstack (the
// interface and local port, where datagrams are received) and, for a
// client, its remote endpoint. A socket's number holds its entry and a
// generation (counted up when the entry is reused), so a closed socket's
// number never reaches the next socket in its entry. The table has a lock,
// held only to search and change entries: netstack is called outside it.

#include "qos/modules/netsockets.h"
#include "qos/modules/netstack.h"
#include "qos/spinlock.h"

#include <cstdint>
#include <optional>
#include <vector>

namespace netsockets {

// An open socket, as sending and receiving need it
struct OpenSocket {
	netstack::Binding binding = netstack::Binding::NONE;
	bool is_client = false;
	Endpoint remote{};	// a client's
};

class SocketTable {
public:
	static constexpr std::uint32_t CAPACITY = 32;

	// A new socket of owner's on binding; nothing if the table is full
	[[nodiscard]] std::optional<Socket> add(std::uint32_t owner, const OpenSocket &socket);

	// A copy of owner's socket; nothing if it isn't one
	[[nodiscard]] std::optional<OpenSocket> find(Socket socket, std::uint32_t owner) const;

	// Take owner's socket out of the table: its binding, to unbind
	[[nodiscard]] std::optional<netstack::Binding> remove(Socket socket, std::uint32_t owner);

	// Take every socket of owner's out: their bindings, to unbind
	[[nodiscard]] std::vector<netstack::Binding> remove_all(std::uint32_t owner);

private:
	struct Entry {
		OpenSocket socket;
		std::uint32_t owner = 0;
		std::uint32_t generation = 0;
		bool is_open = false;
	};

	Entry *entry_of(Socket socket, std::uint32_t owner);
	const Entry *entry_of(Socket socket, std::uint32_t owner) const;

	Entry entries_[CAPACITY]{};
	mutable qos::SpinLock lock_;
};

} // namespace netsockets
