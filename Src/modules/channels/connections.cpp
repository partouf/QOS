// The module channels' table of connections (see connections.h)
#include "connections.h"
#include "qos/memory.h"
#include "qos/spinlock.h"
#include "qos/modules/events.h"
#include "qos/modules/fs.h"
#include "qos/modules/programs.h"

#include <cstdint>
#include <string_view>

namespace channels::connections::detail {

// The index of IN, the one channel that reads (the tables keep indices)
constexpr std::uint32_t IN_INDEX = static_cast<std::uint32_t>(channels::IN);

constexpr std::uint32_t CONNECTIONS = 32;

// No member initialisers: zero, in .bss
Connection connections[CONNECTIONS];
qos::SpinLock table_lock;	// the entries' kind, program and channel
std::uint32_t ended_mailbox;	// programs::TOPIC

// The caller holds table_lock
Connection *find_held(const std::uint32_t program, const std::uint32_t channel)
{
	for (auto &connection : connections) {
		if (connection.kind != Kind::NONE && connection.program == program && connection.channel == channel) {
			return &connection;
		}
	}
	return nullptr;
}

// The caller holds table_lock; nullptr if the table is full
Connection *find_or_claim_held(const std::uint32_t program, const std::uint32_t channel)
{
	if (auto *existing = find_held(program, channel)) {
		return existing;
	}
	for (auto &connection : connections) {
		if (connection.kind == Kind::NONE) {
			connection.program = program;
			connection.channel = channel;
			return &connection;
		}
	}
	return nullptr;
}

} // namespace channels::connections::detail

namespace channels::connections {

bool init()
{
	detail::ended_mailbox = events::new_mailbox();
	return detail::ended_mailbox != events::NONE
		&& events::subscribe(detail::ended_mailbox, events::find_topic(programs::TOPIC), events::ANY) != events::NONE;
}

void forget_ended(bool (&lost_reader)[TERMINALS])
{
	events::Event event{};
	while (events::receive(detail::ended_mailbox, event)) {
		if (event.kind != programs::ENDED) {
			continue;	// LOST: a program's connections stay until the table is full
		}
		const qos::SpinLock::Hold hold{detail::table_lock};
		for (auto &connection : detail::connections) {
			if (connection.kind != Kind::NONE && connection.program == event.key) {
				if (connection.kind == Kind::TERMINAL && connection.channel == detail::IN_INDEX) {
					lost_reader[connection.terminal] = true;
				}
				connection.kind = Kind::NONE;
			}
		}
	}
}

// Its entry stays as it is while the program runs (see connections.h), so
// the caller may use it without the lock
Connection *find(const std::uint32_t program, const std::uint32_t channel)
{
	const qos::SpinLock::Hold hold{detail::table_lock};
	return detail::find_held(program, channel);
}

Connection *terminal_input(const std::uint32_t channel)
{
	auto *connection = channel < COUNT ? find(programs::current(), channel) : nullptr;
	if (connection == nullptr || connection->kind != Kind::TERMINAL) {
		return nullptr;
	}
	if (!connection->has_read) {
		const qos::SpinLock::Hold hold{detail::table_lock};	// has_reader reads it
		connection->has_read = true;
	}
	return connection;
}

bool has_reader(const std::uint32_t terminal)
{
	const qos::SpinLock::Hold hold{detail::table_lock};
	for (const auto &connection : detail::connections) {
		if (connection.kind == Kind::TERMINAL && connection.channel == detail::IN_INDEX && connection.terminal == terminal
			&& connection.has_read) {
			return true;
		}
	}
	return false;
}

bool connect(const std::uint32_t program, const std::uint32_t channel, const Kind kind, const std::uint32_t terminal)
{
	if (channel >= COUNT || program == programs::NONE || terminal >= TERMINALS) {
		return false;
	}
	const qos::SpinLock::Hold hold{detail::table_lock};
	auto *connection = detail::find_or_claim_held(program, channel);
	if (connection == nullptr) {
		return false;
	}
	connection->kind = kind;
	connection->terminal = terminal;
	connection->has_read = false;
	return true;
}

bool connect_file(const std::uint32_t program, const std::uint32_t channel, const std::string_view path, const bool append)
{
	const auto size = fs::size(path);
	if (channel >= COUNT || program == programs::NONE || path.size() > MAX_PATH || size == fs::NO_SIZE) {
		return false;
	}
	const qos::SpinLock::Hold hold{detail::table_lock};	// after fs::size: never during fs
	auto *connection = detail::find_or_claim_held(program, channel);
	if (connection == nullptr) {
		return false;
	}
	connection->kind = Kind::FILE;
	memcpy(connection->path, path.data(), path.size());
	connection->path_length = path.size();
	connection->offset = append && channel != detail::IN_INDEX ? size : 0;	// IN is read from the start
	return true;
}

} // namespace channels::connections
