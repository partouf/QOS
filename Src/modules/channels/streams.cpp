// The calling program's channels as streams (streams.h)
#include "streams.h"

#include "connections.h"
#include "files.h"
#include "input.h"
#include "terminals.h"

#include "qos/modules/channels.h"
#include "qos/modules/fs.h"
#include "qos/modules/programs.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace channels::streams {

void forget_ended()
{
	bool lost_reader[TERMINALS] = {};
	connections::forget_ended(lost_reader);
	input::reset_modes(lost_reader);
}

std::uint32_t write(const std::uint32_t channel, const std::span<const char> data)
{
	if (channel >= COUNT) {
		return 0;
	}
	auto *connection = connections::find(programs::current(), channel);
	if (connection == nullptr || connection->kind != connections::Kind::FILE) {
		if (channel == connections::IN_INDEX) {
			return 0;
		}
		const auto terminal = connection != nullptr && connection->kind == connections::Kind::TERMINAL ? connection->terminal : 0;
		terminals::output(terminal, std::string_view{data.data(), data.size()});
		return data.size();
	}
	// the place first: another program writing the same file goes after it
	const auto start = files::reserve(connection->file, data.size());
	const auto written = fs::write(files::path(connection->file), start, data);
	return written == fs::NO_SIZE ? 0 : written;
}

std::uint32_t read(const std::uint32_t channel, const std::span<char> data, const std::uint32_t milliseconds)
{
	if (const auto *terminal = connections::terminal_input(channel)) {
		return input::read(terminal->terminal, data, milliseconds);
	}
	auto *connection = channel < COUNT ? connections::find(programs::current(), channel) : nullptr;
	if (connection == nullptr || connection->kind != connections::Kind::FILE) {
		return 0;	// the console gives nothing
	}
	const auto start = files::position(connection->file);
	const auto count = fs::read(files::path(connection->file), start, data);
	if (count == fs::NO_SIZE) {
		return 0;
	}
	files::advance(connection->file, start, count);
	return count;
}

std::optional<std::uint32_t> terminal_of(const std::uint32_t channel)
{
	constexpr std::uint32_t FIRST = 0;
	if (channel >= COUNT) {
		return std::nullopt;
	}
	const auto *connection = connections::find(programs::current(), channel);
	const auto kind = connection != nullptr ? connection->kind : connections::Kind::CONSOLE;	// none: the console's
	switch (kind) {
	case connections::Kind::TERMINAL:
		return connection->terminal;
	case connections::Kind::CONSOLE:
		return channel == connections::IN_INDEX ? std::nullopt : std::optional{FIRST};	// IN: nothing by default
	default:
		return std::nullopt;
	}
}

} // namespace channels::streams
