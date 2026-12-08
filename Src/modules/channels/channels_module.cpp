// The ring 0 module channels: where a program's standard streams lead, and
// the terminals they lead to (interface: qos/modules/channels.h). QKernel
// loads it from the file channels, after fs (it imports from it).
//
// Four parts, each in a file of its own:
//
//   connections   which program's channel leads where (a terminal, a file,
//                 or the default: OUT and ERR to terminal 0, IN nothing);
//                 forgets a program's connections at the next call after
//                 it ended (programs::TOPIC)
//   terminals     each terminal's text (its last 500 lines), and the copy
//                 netterm takes of what is written
//   screen        the terminal shown, drawn into VGA text memory, its
//                 scrollback; QKernel hands the screen over with take_screen
//   input         what is typed into each terminal: lines with echo, or in
//                 raw mode each key as an xterm's bytes (key_sequences)
//
// Terminal 0 is reached through QKernel's debug::print, which, like all of
// QKernel's screen output, also goes to the serial port, then comes back
// here through console_write. Files go through fs::read and fs::write, with
// the offset kept in the connection. The calling program comes from
// programs::current().
//
// Programs on several processors call it at once. The locks, always taken
// in this order, each held only as long as needed (never during fs):
// input's, the connection table's, a terminal's, the screen's.
#include "connections.h"
#include "input.h"
#include "screen.h"
#include "terminals.h"
#include "qos/abi/module_api.h"
#include "qos/modules/channels.h"
#include "qos/modules/fs.h"
#include "qos/modules/programs.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace channels::detail {

std::uint32_t index_of(Channel channel);
std::uint32_t index_of(Terminal terminal);

std::uint32_t init(const qos::module_api::Environment &)
{
	return terminals::init() && connections::init() && input::init() ? 0 : 1;
}

// The connections of programs that ended forgotten, and a terminal whose
// reader went with them back to its default modes (for the next program)
void forget_ended()
{
	bool lost_reader[TERMINALS] = {};
	connections::forget_ended(lost_reader);
	input::reset_modes(lost_reader);
}

} // namespace channels::detail

// The tables' index of a channel or terminal (the parts keep plain indices)
std::uint32_t channels::detail::index_of(const Channel channel)
{
	return static_cast<std::uint32_t>(channel);
}

std::uint32_t channels::detail::index_of(const Terminal terminal)
{
	return static_cast<std::uint32_t>(terminal);
}

std::uint32_t channels::write(const Channel channel, const std::span<const char> data)
{
	detail::forget_ended();
	if (detail::index_of(channel) >= COUNT) {
		return 0;
	}
	auto *connection = connections::find(programs::current(), detail::index_of(channel));
	if (connection == nullptr || connection->kind != connections::Kind::FILE) {
		if (channel == IN) {
			return 0;
		}
		const auto terminal = connection != nullptr && connection->kind == connections::Kind::TERMINAL ? connection->terminal : 0;
		terminals::output(terminal, std::string_view{data.data(), data.size()});
		return data.size();
	}
	const auto written = fs::write(connection->path_view(), connection->offset, data);
	if (written == fs::NO_SIZE) {
		return 0;
	}
	connection->offset += written;
	return written;
}

std::uint32_t channels::read(const Channel channel, const std::span<char> data)
{
	detail::forget_ended();
	if (const auto *terminal = connections::terminal_input(detail::index_of(channel))) {
		return input::read(terminal->terminal, data, input::NO_TIME_LIMIT);
	}
	auto *connection = detail::index_of(channel) < COUNT ? connections::find(programs::current(), detail::index_of(channel))
		: nullptr;
	if (connection == nullptr || connection->kind != connections::Kind::FILE) {
		return 0;	// the console gives nothing
	}
	const auto count = fs::read(connection->path_view(), connection->offset, data);
	if (count == fs::NO_SIZE) {
		return 0;
	}
	connection->offset += count;
	return count;
}

bool channels::set_mode(const Channel channel, const std::uint32_t modes)
{
	detail::forget_ended();
	const auto *connection = connections::terminal_input(detail::index_of(channel));
	if (connection == nullptr) {
		return false;
	}
	input::set_mode(connection->terminal, modes);
	return true;
}

std::uint32_t channels::mode(const Channel channel)
{
	detail::forget_ended();
	const auto *connection = connections::terminal_input(detail::index_of(channel));
	return connection != nullptr ? input::mode(connection->terminal) : NO_MODES;
}

std::uint32_t channels::available(const Channel channel)
{
	detail::forget_ended();
	const auto *connection = connections::terminal_input(detail::index_of(channel));
	return connection != nullptr ? input::available(connection->terminal) : NO_MODES;
}

std::uint32_t channels::read_within(const Channel channel, const std::span<char> data, const std::uint32_t milliseconds)
{
	detail::forget_ended();
	const auto *connection = connections::terminal_input(detail::index_of(channel));
	if (connection == nullptr) {
		return channels::read(channel, data);	// a file: as read()
	}
	return input::read(connection->terminal, data, milliseconds);
}

bool channels::connect_console(const std::uint32_t program, const Channel channel)
{
	detail::forget_ended();
	return connections::connect(program, detail::index_of(channel), connections::Kind::CONSOLE, 0);
}

bool channels::attach_terminal(const std::uint32_t program, const Channel channel, const Terminal terminal)
{
	detail::forget_ended();
	return connections::connect(program, detail::index_of(channel), connections::Kind::TERMINAL, detail::index_of(terminal));
}

bool channels::connect_file(const std::uint32_t program, const Channel channel, const std::string_view path,
	const bool append)
{
	detail::forget_ended();
	return connections::connect_file(program, detail::index_of(channel), path, append);
}

channels::Terminal channels::terminal_of(const Channel channel)
{
	constexpr auto FIRST = static_cast<Terminal>(0);
	detail::forget_ended();
	if (detail::index_of(channel) >= COUNT) {
		return NOT_A_TERMINAL;
	}
	const auto *connection = connections::find(programs::current(), detail::index_of(channel));
	if (connection == nullptr) {
		return channel == IN ? NOT_A_TERMINAL : FIRST;	// IN: nothing by default
	}
	switch (connection->kind) {
	case connections::Kind::TERMINAL:
		return static_cast<Terminal>(connection->terminal);
	case connections::Kind::CONSOLE:
		return channel == IN ? NOT_A_TERMINAL : FIRST;
	default:
		return NOT_A_TERMINAL;
	}
}

bool channels::show(const Terminal terminal)
{
	return screen::show(detail::index_of(terminal));
}

channels::Terminal channels::shown()
{
	return static_cast<Terminal>(screen::shown());
}

void channels::scroll(const std::int32_t lines)
{
	screen::scroll(lines);
}

void channels::take_screen(const std::uint32_t screen_cursor)
{
	screen::take(screen_cursor);
}

void channels::console_write(const std::string_view text)
{
	terminals::write(0, text);
}

bool channels::watch(const Terminal terminal)
{
	return terminals::watch(detail::index_of(terminal));
}

std::uint32_t channels::take_output(const Terminal terminal, const std::span<char> out)
{
	return terminals::take_output(detail::index_of(terminal), out);
}

bool channels::inject(const Terminal terminal, const std::span<const char> text)
{
	return input::inject(detail::index_of(terminal), text);
}

namespace channels::detail {

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<channels::write>("write"),
	qos::module_api::export_function<channels::read>("read"),
	qos::module_api::export_function<channels::set_mode>("set_mode"),
	qos::module_api::export_function<channels::mode>("mode"),
	qos::module_api::export_function<channels::available>("available"),
	qos::module_api::export_function<channels::read_within>("read_within"),
	qos::module_api::export_function<channels::connect_console>("connect_console", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::connect_file>("connect_file", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::attach_terminal>("attach_terminal", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::show>("show", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::scroll>("scroll", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::shown>("shown", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::terminal_of>("terminal_of"),
	qos::module_api::export_function<channels::watch>("watch", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::take_output>("take_output", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::inject>("inject", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::take_screen>("take_screen", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::console_write>("console_write", qos::module_api::MODULES_ONLY),
};

} // namespace channels::detail

QOS_MODULE("channels", channels::detail::EXPORTS, channels::detail::init);
