// The module channels' table of connections (see connections.h)
#include "connections.h"
#include "files.h"
#include "qos/memory.h"
#include "qos/spinlock.h"
#include "qos/modules/events.h"
#include "qos/modules/fs.h"
#include "qos/modules/programs.h"

#include <cstdint>
#include <string_view>
#include <vector>

namespace channels::connections::detail {

constexpr std::uint32_t CONNECTIONS = 96;	// three for each of 32 programs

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

// A connection's entry let go of (its file, if it has one); table_lock held
void clear_held(Connection &connection)
{
	if (connection.kind == Kind::FILE) {
		files::release(connection.file);
	}
	connection.kind = Kind::NONE;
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

// Whether path names a stream (fs::STREAMS), there or not
bool is_in_streams(const std::string_view path)
{
	return path.starts_with(fs::STREAMS) && (path.size() == fs::STREAMS.size() || path[fs::STREAMS.size()] == '/');
}

} // namespace channels::connections::detail

namespace channels::connections {

bool init()
{
	detail::ended_mailbox = events::new_mailbox();
	return detail::ended_mailbox != events::NONE
		&& events::subscribe(detail::ended_mailbox, events::find_topic(programs::TOPIC), events::ANY) != events::NONE;
}

void forget_ended(std::vector<std::uint32_t> &ended)
{
	events::Event event{};
	while (events::receive(detail::ended_mailbox, event)) {
		if (event.kind != programs::ENDED) {
			continue;	// LOST: a program's connections stay until the table is full
		}
		remote_terminals::owner_ended(event.key);
		ended.push_back(event.key);
		const qos::SpinLock::Hold hold{detail::table_lock};
		for (auto &connection : detail::connections) {
			if (connection.kind != Kind::NONE && connection.program == event.key) {
				detail::clear_held(connection);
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
		if (connection.kind == Kind::TERMINAL && connection.channel == IN_INDEX && connection.terminal == terminal
			&& connection.has_read) {
			return true;
		}
	}
	return false;
}

bool leads_to(const std::uint32_t terminal)
{
	const qos::SpinLock::Hold hold{detail::table_lock};
	for (const auto &connection : detail::connections) {
		if (connection.kind == Kind::TERMINAL && connection.terminal == terminal) {
			return true;
		}
	}
	return false;
}

bool connect(const std::uint32_t program, const std::uint32_t channel, const Kind kind, const std::uint32_t terminal)
{
	if (channel >= COUNT || program == programs::NONE || terminal >= remote_terminals::ALL_TERMINALS) {
		return false;
	}
	const qos::SpinLock::Hold hold{detail::table_lock};
	auto *connection = detail::find_or_claim_held(program, channel);
	if (connection == nullptr) {
		return false;
	}
	detail::clear_held(*connection);	// what it led to before
	connection->program = program;
	connection->channel = channel;
	connection->kind = kind;
	connection->terminal = terminal;
	connection->has_read = false;
	return true;
}

bool connect_file(const std::uint32_t program, const std::uint32_t channel, const std::string_view path, const bool append)
{
	if (channel >= COUNT || program == programs::NONE) {
		return false;
	}
	if (path == NULL_DEVICE) {
		return connect(program, channel, Kind::NOTHING, 0);
	}
	const auto end = channel == IN_INDEX ? fs::StreamEnd::READER : fs::StreamEnd::WRITER;
	const bool is_stream = fs::connect(path, static_cast<std::uint32_t>(end));
	if (!is_stream && detail::is_in_streams(path)) {
		return false;	// gone, or not the starter's to lead on: the start fails (never read as a file)
	}
	const auto size = is_stream ? 0 : fs::size(path);
	if (size == fs::NO_SIZE) {
		return false;
	}
	const auto file = is_stream ? files::open_stream(path, end)
		: files::open(path, append && channel != IN_INDEX ? size : 0);	// IN is read from the start
	if (!file) {
		if (is_stream) {
			fs::disconnect(path, static_cast<std::uint32_t>(end));
		}
		return false;
	}
	const qos::SpinLock::Hold hold{detail::table_lock};	// after fs::size: never during fs
	auto *connection = detail::find_or_claim_held(program, channel);
	if (connection == nullptr) {
		files::release(*file);
		return false;
	}
	detail::clear_held(*connection);	// what it led to before
	connection->program = program;
	connection->channel = channel;
	connection->kind = Kind::FILE;
	connection->file = *file;
	return true;
}

bool inherit(const std::uint32_t program, const std::uint32_t from)
{
	if (program == programs::NONE || from == programs::NONE || program == from) {
		return false;
	}
	const qos::SpinLock::Hold hold{detail::table_lock};
	for (std::uint32_t channel = 0; channel < COUNT; ++channel) {
		const auto *source = detail::find_held(from, channel);
		if (source == nullptr) {
			continue;	// the default: nothing to take over
		}
		auto *connection = detail::find_or_claim_held(program, channel);
		if (connection == nullptr) {
			for (auto &taken : detail::connections) {	// none or all
				if (taken.kind != Kind::NONE && taken.program == program) {
					detail::clear_held(taken);
				}
			}
			return false;
		}
		detail::clear_held(*connection);
		connection->program = program;
		connection->channel = channel;
		connection->kind = source->kind;
		connection->terminal = source->terminal;
		connection->has_read = false;
		if (source->kind == Kind::FILE) {
			files::hold(source->file);
			connection->file = source->file;
		}
	}
	return true;
}

} // namespace channels::connections
