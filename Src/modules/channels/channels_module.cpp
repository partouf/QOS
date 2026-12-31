// The ring 0 module channels: where a program's standard streams lead, and
// the terminals they lead to (interface: qos/modules/channels.h). QKernel
// loads it from the file channels, after fs (it imports from it).
//
// Its parts, each in a file of its own:
//
//   streams       a program's channels written to and read from, wherever
//                 they lead
//   connections   which program's channel leads where (a terminal, a file,
//                 or the default: OUT and ERR to terminal 0, IN nothing);
//                 forgets a program's connections at the next call after
//                 it ended (programs::TOPIC)
//   terminals     each terminal's text (with its scrollback), and the copy
//                 netterm takes of what is written
//   remote_terminals  terminals made by programs, for elsewhere (sshd)
//   screen        the terminal shown, drawn as VGA text or into a picture
//                 (canvas, font), its scrollback; QKernel hands the screen
//                 over with take_screen
//   input         what is typed into each terminal: lines with echo, or in
//                 raw mode each key as an xterm's bytes (key_sequences)
//
// Terminal 0 is reached through QKernel's debug::print, which, like all of
// QKernel's screen output, also goes to the serial port, then comes back
// here through console_write. Files go through fs::read and fs::write, at
// the position kept in the file's entry (files.cpp), which a program
// started by another shares with it (inherit). The calling program comes from
// programs::current().
//
// Programs on several processors call it at once. The locks, always taken
// in this order, each held only as long as needed (never during fs):
// input's, the connection table's, a terminal's, the screen's.
#include "canvas.h"
#include "connections.h"
#include "font.h"
#include "input.h"
#include "remote_terminals.h"
#include "screen.h"
#include "streams.h"
#include "terminals.h"

#include "qos/memory.h"
#include "qos/modules/channels.h"
#include "qos/abi/module_api.h"
#include "qos/modules/keyboard.h"
#include "qos/modules/programs.h"
#include "qos/modules/uptime.h"

#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>

namespace channels::detail {

// The boot processor's loop. Ended programs also when nobody calls: whoever reads what an ended program wrote to a
// stream waits for its end there
void in_background(std::uintptr_t)
{
	streams::forget_ended();
	input::take_keys();
	keyboard::set_lights(input::is_num_lock_on(screen::shown()) ? keyboard::NUM_LOCK_LIGHT : 0);
	screen::draw_waiting();
}

std::uint32_t init(const qos::module_api::Environment &)
{
	font::load();
	return terminals::init() && remote_terminals::init() && connections::init() && input::init()
		&& uptime::in_background(&in_background, 0) ? 0 : 1;
}

// The parts' index of a channel or terminal (they keep plain indices)
std::uint32_t index_of(const Channel channel)
{
	return static_cast<std::uint32_t>(channel);
}

std::uint32_t index_of(const Terminal terminal)
{
	return static_cast<std::uint32_t>(terminal);
}

// The terminal reading the caller's channel; nullptr if none does
const connections::Connection *terminal_input(const Channel channel)
{
	return connections::terminal_input(index_of(channel));
}

} // namespace channels::detail

std::uint32_t channels::write(const Channel channel, const std::span<const char> data)
{
	streams::forget_ended();
	return streams::write(detail::index_of(channel), data);
}

std::uint32_t channels::read(const Channel channel, const std::span<char> data)
{
	streams::forget_ended();
	return streams::read(detail::index_of(channel), data, input::NO_TIME_LIMIT);
}

bool channels::is_num_lock_on(const Channel channel)
{
	streams::forget_ended();
	const auto *connection = detail::terminal_input(channel);
	return connection != nullptr && !remote_terminals::is_remote(connection->terminal) && input::is_num_lock_on(connection->terminal);
}

bool channels::set_mode(const Channel channel, const std::uint32_t modes)
{
	streams::forget_ended();
	const auto *connection = detail::terminal_input(channel);
	if (connection == nullptr) {
		return false;
	}
	if (remote_terminals::is_remote(connection->terminal)) {
		remote_terminals::set_mode(connection->terminal, modes, programs::current());
	} else {
		input::set_mode(connection->terminal, modes, programs::current());
	}
	return true;
}

std::uint32_t channels::mode(const Channel channel)
{
	streams::forget_ended();
	const auto *connection = detail::terminal_input(channel);
	if (connection == nullptr) {
		return NO_MODES;
	}
	return remote_terminals::is_remote(connection->terminal) ? remote_terminals::mode(connection->terminal)
		: input::mode(connection->terminal);
}

std::uint32_t channels::available(const Channel channel)
{
	streams::forget_ended();
	const auto *connection = detail::terminal_input(channel);
	if (connection == nullptr) {
		return NO_MODES;
	}
	return remote_terminals::is_remote(connection->terminal) ? remote_terminals::available(connection->terminal)
		: input::available(connection->terminal);
}

std::uint32_t channels::read_within(const Channel channel, const std::span<char> data, const std::uint32_t milliseconds)
{
	streams::forget_ended();
	return streams::read(detail::index_of(channel), data, milliseconds);	// a file: as read()
}

bool channels::connect_console(const std::uint32_t program, const Channel channel)
{
	streams::forget_ended();
	return connections::connect(program, detail::index_of(channel), connections::Kind::CONSOLE, 0);
}

bool channels::attach_terminal(const std::uint32_t program, const Channel channel, const Terminal terminal)
{
	streams::forget_ended();
	return connections::connect(program, detail::index_of(channel), connections::Kind::TERMINAL, detail::index_of(terminal));
}

bool channels::connect_file(const std::uint32_t program, const Channel channel, const std::string_view path,
	const bool append)
{
	streams::forget_ended();
	return connections::connect_file(program, detail::index_of(channel), path, append);
}

bool channels::inherit(const std::uint32_t program, const std::uint32_t from)
{
	streams::forget_ended();
	return connections::inherit(program, from);
}

channels::Terminal channels::terminal_of(const Channel channel)
{
	streams::forget_ended();
	const auto terminal = streams::terminal_of(detail::index_of(channel));
	return terminal ? static_cast<Terminal>(*terminal) : NOT_A_TERMINAL;
}

channels::Terminal channels::input_of(const std::uint32_t program)
{
	streams::forget_ended();
	const auto terminal = streams::terminal_of(program, detail::index_of(IN));
	return terminal ? static_cast<Terminal>(*terminal) : NOT_A_TERMINAL;
}

bool channels::size(const Channel channel, const std::span<char> out)
{
	streams::forget_ended();
	const auto terminal = streams::terminal_of(detail::index_of(channel));
	if (out.size() != sizeof(Size) || !terminal) {
		return false;
	}
	const auto size = remote_terminals::is_remote(*terminal) ? remote_terminals::size(*terminal) : screen::size();
	memcpy(out.data(), &size, sizeof(size));
	return true;
}

channels::Terminal channels::open_remote(const std::uint32_t columns, const std::uint32_t rows)
{
	streams::forget_ended();
	const auto terminal = remote_terminals::open(programs::current(), {columns, rows});
	return terminal < remote_terminals::ALL_TERMINALS ? static_cast<Terminal>(terminal) : NOT_A_TERMINAL;
}

bool channels::resize_remote(const Terminal terminal, const std::uint32_t columns, const std::uint32_t rows)
{
	return remote_terminals::resize(programs::current(), detail::index_of(terminal), {columns, rows});
}

std::uint32_t channels::type_remote(const Terminal terminal, const std::span<const char> bytes)
{
	return remote_terminals::type(programs::current(), detail::index_of(terminal), bytes);
}

std::uint32_t channels::take_remote(const Terminal terminal, const std::span<char> out)
{
	return remote_terminals::take(programs::current(), detail::index_of(terminal), out);
}

bool channels::close_remote(const Terminal terminal)
{
	return remote_terminals::close(programs::current(), detail::index_of(terminal));
}

bool channels::owns_remote(const std::uint32_t program, const Terminal terminal)
{
	return remote_terminals::is_owner(program, detail::index_of(terminal));
}

std::uint32_t channels::remote_ready(const Terminal terminal)
{
	return remote_terminals::ready(programs::current(), detail::index_of(terminal));
}

bool channels::watch_remote(const Terminal terminal)
{
	return remote_terminals::watch(programs::current(), detail::index_of(terminal));
}

void channels::unwatch_remote()
{
	remote_terminals::unwatch(programs::current());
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

bool channels::use_picture(const std::span<const char> picture)
{
	Picture given;
	if (picture.size() != sizeof(given)) {
		return false;
	}
	memcpy(&given, picture.data(), sizeof(given));
	return screen::use_picture(given);
}

void channels::use_text()
{
	screen::use_text();
}

bool channels::picture_size(const std::span<char> out)
{
	PictureSize size;
	if (out.size() != sizeof(size) || !screen::picture_size(size)) {
		return false;
	}
	memcpy(out.data(), &size, sizeof(size));
	return true;
}

void channels::cover(const Terminal terminal, const bool is_covered)
{
	screen::cover(detail::index_of(terminal), is_covered);
}

bool channels::draw_rows(const Terminal terminal, const std::uint32_t row, const std::uint32_t rows, const std::uintptr_t pixels,
	const std::uint32_t pitch)
{
	return screen::draw_rows(detail::index_of(terminal), row, rows, reinterpret_cast<const std::uint8_t *>(pixels), pitch);
}

bool channels::has_hidden()
{
	return screen::has_hidden();
}

bool channels::draw_hidden(const Terminal terminal, const std::uint32_t row, const std::uint32_t rows,
	const std::uintptr_t pixels, const std::uint32_t pitch)
{
	return screen::draw_hidden(detail::index_of(terminal), row, rows, reinterpret_cast<const std::uint8_t *>(pixels), pitch);
}

bool channels::flip(const Terminal terminal)
{
	return screen::flip(detail::index_of(terminal));
}

bool channels::is_flipping()
{
	return screen::is_flipping();
}

void channels::leave_picture()
{
	canvas::leave_picture();
}

void channels::console_write(const std::string_view text)
{
	terminals::write(0, text);
}

std::uint32_t channels::font_rows(const std::uint8_t character, const std::span<char> into)
{
	static_assert(FONT_WIDTH == font::WIDTH && FONT_MOST_ROWS == font::MOST_ROWS);
	const auto rows = font::height();
	if (rows == 0 || into.size() < rows) {
		return 0;
	}
	memcpy(into.data(), font::rows_of(character), rows);
	return rows;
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

// Showing a terminal: also for daemons (probed's qos.show)
constexpr std::uint32_t DAEMONS_AND_UP = qos::module_api::up_to_clearance(programs::CLEARANCE_DAEMONS);

constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<channels::write>("write"),
	qos::module_api::export_function<channels::read>("read"),
	qos::module_api::export_function<channels::set_mode>("set_mode"),
	qos::module_api::export_function<channels::mode>("mode"),
	qos::module_api::export_function<channels::is_num_lock_on>("is_num_lock_on"),
	qos::module_api::export_function<channels::available>("available"),
	qos::module_api::export_function<channels::read_within>("read_within"),
	qos::module_api::export_function<channels::connect_console>("connect_console", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::connect_file>("connect_file", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::attach_terminal>("attach_terminal", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::inherit>("inherit", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::show>("show", detail::DAEMONS_AND_UP),
	qos::module_api::export_function<channels::scroll>("scroll", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::shown>("shown", detail::DAEMONS_AND_UP),
	qos::module_api::export_function<channels::terminal_of>("terminal_of"),
	qos::module_api::export_function<channels::input_of>("input_of", detail::DAEMONS_AND_UP),
	qos::module_api::export_function<static_cast<bool (*)(channels::Channel, std::span<char>)>(channels::size)>("size"),
	qos::module_api::export_function<channels::watch>("watch", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::take_output>("take_output", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::inject>("inject", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::take_screen>("take_screen", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<static_cast<bool (*)(std::span<const char>)>(channels::use_picture)>("use_picture",
		qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::use_text>("use_text", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::picture_size>("picture_size", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::cover>("cover", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::draw_rows>("draw_rows", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::open_remote>("open_remote"),
	qos::module_api::export_function<channels::resize_remote>("resize_remote"),
	qos::module_api::export_function<channels::type_remote>("type_remote"),
	qos::module_api::export_function<channels::take_remote>("take_remote"),
	qos::module_api::export_function<channels::close_remote>("close_remote"),
	qos::module_api::export_function<channels::owns_remote>("owns_remote", detail::DAEMONS_AND_UP),
	qos::module_api::export_function<channels::remote_ready>("remote_ready", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::watch_remote>("watch_remote", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::unwatch_remote>("unwatch_remote", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::has_hidden>("has_hidden", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::draw_hidden>("draw_hidden", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::flip>("flip", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::is_flipping>("is_flipping", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::leave_picture>("leave_picture", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::console_write>("console_write", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<channels::font_rows>("font_rows"),
};

} // namespace channels::detail

QOS_MODULE("channels", channels::detail::EXPORTS, channels::detail::init);
