// The ring 0 module channels: where a program's standard streams lead
// (interface: qos/modules/channels.h). QKernel loads it from the file
// channels, after fs (it imports from it).
//
// A table of connections (program, channel -> screen or file); a channel
// without one has the default (OUT and ERR: the screen, IN: nothing). The
// screen is QKernel's debug::print for now (which, like all screen output,
// also goes to the serial port); files go through fs::read and
// fs::write, with the offset kept here. The calling program comes from
// programs::current(); the module subscribes to programs::TOPIC and forgets
// a program's connections at the start of its next call after the program
// ended.
#include "qos/memory.h"
#include "qos/abi/module_api.h"
#include "qos/modules/channels.h"
#include "qos/modules/debug.h"
#include "qos/modules/events.h"
#include "qos/modules/fs.h"
#include "qos/modules/programs.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace channels::detail {

constexpr std::uint32_t CONNECTIONS = 32;
constexpr std::uint32_t MAX_PATH = 64;

enum class Kind : std::uint8_t {
	NONE,		// free slot
	CONSOLE,
	FILE,
};

struct Connection {
	Kind kind;
	std::uint32_t program;
	std::uint32_t channel;
	char path[MAX_PATH];
	std::uint32_t path_length;
	std::uint32_t offset;	// where the next byte is written or read

	std::string_view path_view() const { return {path, path_length}; }
};

// No member initialisers: zero, in .bss
Connection connections[CONNECTIONS];
std::uint32_t mailbox;	// programs::TOPIC

std::uint32_t init(const qos::module_api::Environment &)
{
	mailbox = events::open_mailbox();
	const auto topic = events::find_topic(programs::TOPIC);
	return mailbox == events::NONE || events::subscribe(mailbox, topic, events::ANY) == events::NONE ? 1 : 0;
}

// Forget the connections of programs that ended
void forget_ended()
{
	events::Event event{};
	while (events::receive(mailbox, event)) {
		if (event.kind != programs::ENDED) {
			continue;	// LOST: a program's connections stay until the table is full
		}
		for (auto &connection : connections) {
			if (connection.kind != Kind::NONE && connection.program == event.key) {
				connection.kind = Kind::NONE;
			}
		}
	}
}

Connection *find(const std::uint32_t program, const std::uint32_t channel)
{
	for (auto &connection : connections) {
		if (connection.kind != Kind::NONE && connection.program == program && connection.channel == channel) {
			return &connection;
		}
	}
	return nullptr;
}

// The connection for program's channel, a free one if there is none; nullptr
// if the table is full
Connection *take(const std::uint32_t program, const std::uint32_t channel)
{
	if (auto *existing = find(program, channel)) {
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

} // namespace channels::detail

std::uint32_t channels::write(const std::uint32_t channel, const std::span<const char> data)
{
	detail::forget_ended();
	if (channel >= COUNT) {
		return 0;
	}
	auto *connection = detail::find(programs::current(), channel);
	if (connection == nullptr || connection->kind == detail::Kind::CONSOLE) {
		if (channel == IN) {
			return 0;
		}
		debug::print(std::string_view{data.data(), data.size()});	// also goes to the serial port
		return data.size();
	}
	const auto written = fs::write(connection->path_view(), connection->offset, data);
	if (written == fs::NO_SIZE) {
		return 0;
	}
	connection->offset += written;
	return written;
}

std::uint32_t channels::read(const std::uint32_t channel, const std::span<char> data)
{
	detail::forget_ended();
	auto *connection = channel < COUNT ? detail::find(programs::current(), channel) : nullptr;
	if (connection == nullptr || connection->kind != detail::Kind::FILE) {
		return 0;	// the screen gives nothing (no keyboard yet)
	}
	const auto count = fs::read(connection->path_view(), connection->offset, data);
	if (count == fs::NO_SIZE) {
		return 0;
	}
	connection->offset += count;
	return count;
}

bool channels::connect_console(const std::uint32_t program, const std::uint32_t channel)
{
	detail::forget_ended();
	auto *connection = channel < COUNT && program != programs::NONE ? detail::take(program, channel) : nullptr;
	if (connection == nullptr) {
		return false;
	}
	connection->kind = detail::Kind::CONSOLE;
	return true;
}

bool channels::connect_file(const std::uint32_t program, const std::uint32_t channel, const std::string_view path,
	const bool append)
{
	detail::forget_ended();
	const auto size = fs::size(path);
	if (channel >= COUNT || program == programs::NONE || path.size() > detail::MAX_PATH || size == fs::NO_SIZE) {
		return false;
	}
	auto *connection = detail::take(program, channel);
	if (connection == nullptr) {
		return false;
	}
	connection->kind = detail::Kind::FILE;
	memcpy(connection->path, path.data(), path.size());
	connection->path_length = path.size();
	connection->offset = append && channel != IN ? size : 0;	// IN is read from the start
	return true;
}

namespace channels::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<channels::write>("write"),
	qos::module_api::export_function<channels::read>("read"),
	qos::module_api::export_function<channels::connect_console>("connect_console", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::connect_file>("connect_file", qos::module_api::MODULES_ONLY),
};

} // namespace channels::detail

QOS_MODULE("channels", channels::detail::EXPORTS, channels::detail::init, 0);
