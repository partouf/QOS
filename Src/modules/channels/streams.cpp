// The calling program's channels as streams (streams.h)
#include "streams.h"

#include "connections.h"
#include "files.h"
#include "input.h"
#include "remote_terminals.h"
#include "terminals.h"

#include "qos/modules/channels.h"
#include "qos/modules/fs.h"
#include "qos/modules/programs.h"
#include "qos/modules/uptime.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace channels::streams::detail {

constexpr std::uint32_t STREAM_WAIT_MICROSECONDS = 100;

// Rests before another look at a stream; the other side may have ended
// meanwhile, which only this finds out
void wait_for_other_side()
{
	uptime::nap(STREAM_WAIT_MICROSECONDS);	// on a shared core the other side may run now
	forget_ended();
}

std::uint32_t write_stream(const std::string_view path, const std::span<const char> data)
{
	std::size_t done = 0;
	while (done < data.size()) {
		const auto written = fs::write(path, 0, data.subspan(done));
		if (written == fs::NO_SIZE) {
			return BROKEN;
		}
		if (written == fs::NOT_YET) {
			wait_for_other_side();
		} else {
			done += written;
		}
	}
	return static_cast<std::uint32_t>(done);
}

std::uint32_t read_stream(const std::string_view path, const std::span<char> data, const std::uint32_t milliseconds)
{
	const auto start = uptime::milliseconds();
	for (;;) {
		const auto count = fs::read(path, 0, data);
		if (count != fs::NOT_YET) {
			return count == fs::NO_SIZE ? 0 : count;
		}
		if (milliseconds != input::NO_TIME_LIMIT && uptime::milliseconds() - start >= milliseconds) {
			return 0;
		}
		wait_for_other_side();
	}
}

} // namespace channels::streams::detail

namespace channels::streams {

void forget_ended()
{
	bool lost_reader[remote_terminals::ALL_TERMINALS] = {};
	connections::forget_ended(lost_reader);
	bool shown[TERMINALS];
	for (std::uint32_t terminal = 0; terminal < remote_terminals::ALL_TERMINALS; ++terminal) {
		if (terminal < TERMINALS) {
			shown[terminal] = lost_reader[terminal];
		} else if (lost_reader[terminal]) {
			remote_terminals::set_mode(terminal, DEFAULT_MODES);
		}
	}
	input::reset_modes(shown);
}

std::uint32_t write(const std::uint32_t channel, const std::span<const char> data)
{
	if (channel >= COUNT) {
		return 0;
	}
	auto *connection = connections::find(programs::current(), channel);
	if (connection != nullptr && connection->kind == connections::Kind::NOTHING) {
		return channel == connections::IN_INDEX ? 0 : data.size();
	}
	if (connection == nullptr || connection->kind != connections::Kind::FILE) {
		if (channel == connections::IN_INDEX) {
			return 0;
		}
		const auto terminal = connection != nullptr && connection->kind == connections::Kind::TERMINAL ? connection->terminal : 0;
		if (remote_terminals::is_remote(terminal)) {
			return remote_terminals::write(terminal, data);
		}
		terminals::output(terminal, std::string_view{data.data(), data.size()});
		return data.size();
	}
	if (files::is_stream(connection->file)) {
		return detail::write_stream(files::path(connection->file), data);
	}
	// the place first: another program writing the same file goes after it
	const auto start = files::reserve(connection->file, data.size());
	const auto written = fs::write(files::path(connection->file), start, data);
	return written == fs::NO_SIZE ? 0 : written;
}

std::uint32_t read(const std::uint32_t channel, const std::span<char> data, const std::uint32_t milliseconds)
{
	if (const auto *terminal = connections::terminal_input(channel)) {
		return remote_terminals::is_remote(terminal->terminal)
			? remote_terminals::read(terminal->terminal, data, milliseconds)
			: input::read(terminal->terminal, data, milliseconds);
	}
	auto *connection = channel < COUNT ? connections::find(programs::current(), channel) : nullptr;
	if (connection == nullptr || connection->kind != connections::Kind::FILE) {
		return 0;	// the console gives nothing
	}
	if (files::is_stream(connection->file)) {
		return detail::read_stream(files::path(connection->file), data, milliseconds);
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
