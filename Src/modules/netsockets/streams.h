#pragma once

// The table of stream sockets and listeners (TCP): who owns which, and the
// netstack connection or listener behind it. A number holds its entry and
// a generation (counted up when the entry is reused), so a closed stream's
// number never reaches the next one in its entry; a stream's number never
// works as a listener's or the other way round. Entries are made a block at
// a time as they are needed (never moved or freed), up to MAX_ENTRIES (as
// many as there are ports). One lock, held only to search and change
// entries: netstack is called outside it.

#include "qos/modules/netsockets.h"
#include "qos/modules/netstack.h"
#include "qos/spinlock.h"

#include <cstdint>
#include <optional>
#include <vector>

namespace netsockets {

class StreamTable {
public:
	static constexpr std::uint32_t BLOCK = 64;
	static constexpr std::uint32_t MAX_ENTRIES = 65536;	// a number holds its entry in 16 bits

	// What an entry stands for in netstack
	enum class Kind : std::uint8_t {
		STREAM,		// a netstack::Connection
		LISTENER,	// a netstack::Listener
	};

	struct Taken {
		Kind kind{};
		std::uint32_t netstack_number = 0;
	};

	// A new entry of owner's for netstack's number; nothing at MAX_ENTRIES or without memory
	[[nodiscard]] std::optional<std::uint32_t> add(std::uint32_t owner, Kind kind, std::uint32_t netstack_number);

	// netstack's number behind owner's entry of that kind; nothing if it isn't one
	[[nodiscard]] std::optional<std::uint32_t> find(std::uint32_t number, std::uint32_t owner, Kind kind) const;

	// Take owner's entry out: netstack's number, to close
	[[nodiscard]] std::optional<std::uint32_t> remove(std::uint32_t number, std::uint32_t owner, Kind kind);

	// Take every entry of owner's out
	[[nodiscard]] std::vector<Taken> remove_all(std::uint32_t owner);

private:
	struct Entry {
		Kind kind{};
		std::uint32_t netstack_number = 0;
		std::uint32_t owner = 0;
		std::uint32_t generation = 0;
		bool is_open = false;
	};

	Entry *entry_of(std::uint32_t number, std::uint32_t owner, Kind kind);
	const Entry *entry_of(std::uint32_t number, std::uint32_t owner, Kind kind) const;

	// (lock_ held)
	Entry &at(const std::uint32_t index) const { return blocks_[index / BLOCK][index % BLOCK]; }

	Entry *blocks_[MAX_ENTRIES / BLOCK] = {};
	std::uint32_t count_ = 0;	// entries made, whole blocks
	mutable qos::SpinLock lock_;	// blocks_, count_, the entries
};

} // namespace netsockets
