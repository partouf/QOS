// The module channels' remote terminals (see remote_terminals.h)
#include "remote_terminals.h"
#include "unicode.h"

#include "connections.h"
#include "input.h"

#include "qos/memory.h"
#include "qos/spinlock.h"
#include "qos/modules/programs.h"
#include "qos/modules/sockets.h"
#include "qos/modules/threads.h"
#include "qos/modules/uptime.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace channels::remote_terminals::detail {

constexpr std::size_t MOST_WAITING = 16 * 1024;	// written and not taken
constexpr std::size_t MOST_TYPED = 4096;	// typed and not read
constexpr std::size_t MOST_TYPING = 255;	// in one line
constexpr std::uint32_t REST = 1000;	// microseconds, when no flow can be woken

// A thread that waits
struct Flow {
	std::uint32_t program;
	std::uint32_t thread;

	friend bool operator==(const Flow &, const Flow &) = default;
};

struct Remote {
	std::uint32_t owner = programs::NONE;	// NONE: closed
	Size size{};
	std::uint32_t modes = DEFAULT_MODES;
	std::uint32_t modes_by = programs::NONE;	// as channels::input's
	std::string written;	// and not taken yet
	unicode::Utf8Reader utf_8;	// what is written, a character over more than one write
	std::string typed;	// and not read yet
	std::string typing;	// canonical: the line so far
	bool has_end = false;	// canonical: Ctrl+D on an empty line, for one read
	char last_written = 0;
	std::vector<Flow> near;	// waiting to read or write
	std::vector<Flow> far;	// the owner's, waiting for output, or for room to type
	qos::SpinLock lock;	// only threads' own is taken under it (wake)
};

Remote *remotes[REMOTE_TERMINALS];	// made by init

Remote &at(const std::uint32_t terminal) { return *remotes[terminal - TERMINALS]; }

Flow calling_flow() { return {programs::current(), threads::self()}; }

// Until something changes for the near side, at most microseconds (0: no
// limit). is_waiting (lock held): whether there is still nothing for the caller
template <typename IsWaiting>
void wait(Remote &remote, const std::uint32_t microseconds, const IsWaiting &is_waiting)
{
	if (!threads::prepare_wake()) {
		uptime::nap(REST);	// the program is being ended, or no room
		return;
	}
	const auto flow = calling_flow();
	bool is_recorded = false;
	{
		const qos::SpinLock::Hold hold{remote.lock};
		if (is_waiting()) {
			remote.near.push_back(flow);
			is_recorded = true;
		}
	}
	if (!is_recorded) {
		threads::cancel_wake();
		return;
	}
	static_cast<void>(threads::wait_for_wake(microseconds));
	const qos::SpinLock::Hold hold{remote.lock};
	std::erase(remote.near, flow);
}

// Lock held from here on

void wake(const std::vector<Flow> &flows)
{
	for (const auto &flow : flows) {
		static_cast<void>(threads::wake(flow.program, flow.thread));
	}
}

bool has_room_to_type(const Remote &remote)
{
	return remote.typed.size() + remote.typing.size() < MOST_TYPED;
}

void add_utf_8(std::string &text, const char32_t character)
{
	constexpr char32_t LOW_BITS = 0x3F;
	if (character < 0x800) {
		text += static_cast<char>(0xC0 | character >> 6);
	} else if (character < 0x10000) {
		text += static_cast<char>(0xE0 | character >> 12);
		text += static_cast<char>(0x80 | (character >> 6 & LOW_BITS));
	} else {
		text += static_cast<char>(0xF0 | character >> 18);
		text += static_cast<char>(0x80 | (character >> 12 & LOW_BITS));
		text += static_cast<char>(0x80 | (character >> 6 & LOW_BITS));
	}
	text += static_cast<char>(0x80 | (character & LOW_BITS));
}

// As the far side's terminal, an xterm, needs it: it doesn't go to the
// start of the line by itself, knows no new page, and takes UTF-8. What
// is UTF-8 already goes as it is; other bytes from 0x80 on are the font's
// characters (unicode.h)
void add_written(Remote &remote, const char c)
{
	const auto step = remote.utf_8.feed(static_cast<std::uint8_t>(c));
	for (std::uint32_t i = 0; i < step.stray_count; ++i) {
		add_utf_8(remote.written, unicode::of_glyph(step.stray[i]));
	}
	if (!step.character) {
		return;
	}
	const auto character = *step.character;
	if (character == '\n' && remote.last_written != '\r') {
		remote.written += '\r';
	}
	if (character == '\f') {
		remote.written += "\x1B[2J\x1B[H";
	} else if (character >= 0x80) {
		add_utf_8(remote.written, character);
	} else {
		remote.written += static_cast<char>(character);
	}
	remote.last_written = character < 0x80 ? static_cast<char>(character) : '\0';
}

void echo(Remote &remote, const std::string_view text)
{
	for (const char c : text) {
		if (remote.written.size() < MOST_WAITING) {
			add_written(remote, c);
		}
	}
}

// A byte typed in canonical mode
void type_in_line(Remote &remote, const char c)
{
	constexpr char END = 0x04;	// Ctrl+D
	constexpr char DELETE = 0x7F;	// what Backspace sends
	const bool is_echoed = (remote.modes & MODE_ECHO) != 0;
	if (c == '\n' || (c == '\r' && (remote.modes & MODE_CR_TO_NL) != 0)) {
		remote.typed += remote.typing;
		remote.typed += '\n';
		remote.typing.clear();
		if (is_echoed) {
			echo(remote, "\n");
		}
	} else if (c == DELETE || c == '\b') {
		if (!remote.typing.empty()) {
			remote.typing.pop_back();
			if (is_echoed) {
				echo(remote, "\b \b");
			}
		}
	} else if (c == END) {
		remote.has_end = remote.typing.empty();
		remote.typed += remote.typing;
		remote.typing.clear();
	} else if (((c >= ' ' && c <= '~') || c == '\t') && remote.typing.size() < MOST_TYPING) {
		remote.typing += c;
		if (is_echoed) {
			echo(remote, {&c, 1});
		}
	}
}

void type_raw(Remote &remote, char c)
{
	if (c == '\r' && (remote.modes & MODE_CR_TO_NL) != 0) {
		c = '\n';
	}
	remote.typed += c;
	if ((remote.modes & MODE_ECHO) != 0 && ((c >= ' ' && c <= '~') || c == '\n')) {
		echo(remote, {&c, 1});
	}
}

} // namespace channels::remote_terminals::detail

namespace channels::remote_terminals {

bool is_remote(const std::uint32_t terminal)
{
	return terminal >= TERMINALS && terminal < ALL_TERMINALS;
}

bool init()
{
	for (auto &remote : detail::remotes) {
		remote = new detail::Remote;
	}
	return true;
}

std::uint32_t open(const std::uint32_t owner, const Size size)
{
	if (owner == programs::NONE) {
		return ALL_TERMINALS;
	}
	for (std::uint32_t terminal = TERMINALS; terminal < ALL_TERMINALS; ++terminal) {
		if (connections::leads_to(terminal)) {
			continue;	// closed, but a program of the one before still runs there
		}
		auto &remote = detail::at(terminal);
		const qos::SpinLock::Hold hold{remote.lock};
		if (remote.owner != programs::NONE) {
			continue;
		}
		remote.owner = owner;
		remote.size = size;
		remote.modes = DEFAULT_MODES;
		remote.modes_by = programs::NONE;
		remote.written.clear();
		remote.utf_8 = {};
		remote.typed.clear();
		remote.typing.clear();
		remote.has_end = false;
		remote.last_written = 0;
		return terminal;
	}
	return ALL_TERMINALS;
}

bool is_owner(const std::uint32_t program, const std::uint32_t terminal)
{
	if (!is_remote(terminal) || program == programs::NONE) {
		return false;
	}
	auto &remote = detail::at(terminal);
	const qos::SpinLock::Hold hold{remote.lock};
	return remote.owner == program;
}

bool close(const std::uint32_t owner, const std::uint32_t terminal)
{
	if (!is_owner(owner, terminal)) {
		return false;
	}
	auto &remote = detail::at(terminal);
	const qos::SpinLock::Hold hold{remote.lock};
	remote.owner = programs::NONE;
	detail::wake(remote.near);
	return true;
}

bool resize(const std::uint32_t owner, const std::uint32_t terminal, const Size size)
{
	if (!is_owner(owner, terminal)) {
		return false;
	}
	auto &remote = detail::at(terminal);
	const qos::SpinLock::Hold hold{remote.lock};
	remote.size = size;
	return true;
}

std::uint32_t type(const std::uint32_t owner, const std::uint32_t terminal, const std::span<const char> bytes)
{
	if (!is_owner(owner, terminal)) {
		return 0;
	}
	auto &remote = detail::at(terminal);
	const qos::SpinLock::Hold hold{remote.lock};
	std::uint32_t taken = 0;
	for (const char c : bytes) {
		if (!detail::has_room_to_type(remote)) {
			break;	// the rest when some of it was read
		}
		if ((remote.modes & MODE_CANONICAL) != 0) {
			detail::type_in_line(remote, c);
		} else {
			detail::type_raw(remote, c);
		}
		++taken;
	}
	detail::wake(remote.near);
	return taken;
}

std::uint32_t take(const std::uint32_t owner, const std::uint32_t terminal, const std::span<char> out)
{
	if (!is_owner(owner, terminal)) {
		return 0;
	}
	auto &remote = detail::at(terminal);
	const qos::SpinLock::Hold hold{remote.lock};
	const auto count = std::min(remote.written.size(), out.size());
	memcpy(out.data(), remote.written.data(), count);
	const bool was_full = remote.written.size() >= detail::MOST_WAITING;
	remote.written.erase(0, count);
	if (was_full) {
		detail::wake(remote.near);
	}
	return count;
}

std::uint32_t ready(const std::uint32_t owner, const std::uint32_t terminal)
{
	if (!is_owner(owner, terminal)) {
		return ::sockets::READABLE | ::sockets::WRITABLE;
	}
	auto &remote = detail::at(terminal);
	const qos::SpinLock::Hold hold{remote.lock};
	return (remote.written.empty() ? 0 : ::sockets::READABLE) | (detail::has_room_to_type(remote) ? ::sockets::WRITABLE : 0);
}

bool watch(const std::uint32_t owner, const std::uint32_t terminal)
{
	if (!is_owner(owner, terminal)) {
		return false;
	}
	auto &remote = detail::at(terminal);
	const auto flow = detail::calling_flow();
	const qos::SpinLock::Hold hold{remote.lock};
	remote.far.push_back(flow);
	return true;
}

void unwatch(const std::uint32_t owner)
{
	const detail::Flow flow{owner, threads::self()};
	for (auto *const remote : detail::remotes) {
		const qos::SpinLock::Hold hold{remote->lock};
		std::erase(remote->far, flow);
	}
}

void owner_ended(const std::uint32_t program)
{
	for (std::uint32_t terminal = TERMINALS; terminal < ALL_TERMINALS; ++terminal) {
		static_cast<void>(close(program, terminal));
	}
}

std::uint32_t write(const std::uint32_t terminal, const std::span<const char> data)
{
	auto &remote = detail::at(terminal);
	std::size_t done = 0;
	for (;;) {
		{
			const qos::SpinLock::Hold hold{remote.lock};
			if (remote.owner == programs::NONE) {
				return BROKEN;
			}
			while (done < data.size() && remote.written.size() < detail::MOST_WAITING) {
				detail::add_written(remote, data[done++]);
			}
			detail::wake(remote.far);
		}
		if (done == data.size()) {
			return done;
		}
		detail::wait(remote, 0, [&] { return remote.owner != programs::NONE && remote.written.size() >= detail::MOST_WAITING; });
	}
}

std::uint32_t read(const std::uint32_t terminal, const std::span<char> data, const std::uint32_t milliseconds)
{
	if (data.empty()) {
		return 0;
	}
	constexpr std::uint32_t LONGEST_MS = 4000000;	// in microseconds still a 32-bit number
	auto &remote = detail::at(terminal);
	const auto start = uptime::milliseconds();
	for (;;) {
		{
			const qos::SpinLock::Hold hold{remote.lock};
			if (!remote.typed.empty()) {
				const auto count = std::min(remote.typed.size(), data.size());
				memcpy(data.data(), remote.typed.data(), count);
				const bool was_full = !detail::has_room_to_type(remote);
				remote.typed.erase(0, count);
				if (was_full) {
					detail::wake(remote.far);
				}
				return count;
			}
			if (remote.has_end || remote.owner == programs::NONE) {
				remote.has_end = false;
				return 0;
			}
		}
		const auto waited = uptime::milliseconds() - start;
		if (milliseconds != input::NO_TIME_LIMIT && waited >= milliseconds) {
			return 0;
		}
		const auto left = milliseconds == input::NO_TIME_LIMIT ? 0 : std::min(milliseconds - waited, LONGEST_MS);	// 0: no limit
		detail::wait(remote, left * 1000, [&] {
			return remote.typed.empty() && !remote.has_end && remote.owner != programs::NONE;
		});
	}
}

std::uint32_t available(const std::uint32_t terminal)
{
	auto &remote = detail::at(terminal);
	const qos::SpinLock::Hold hold{remote.lock};
	return remote.typed.size();
}

std::uint32_t mode(const std::uint32_t terminal)
{
	auto &remote = detail::at(terminal);
	const qos::SpinLock::Hold hold{remote.lock};
	return remote.modes;
}

void set_mode(const std::uint32_t terminal, const std::uint32_t modes, const std::uint32_t by)
{
	auto &remote = detail::at(terminal);
	const qos::SpinLock::Hold hold{remote.lock};
	if ((modes & MODE_CANONICAL) == 0) {
		remote.typed += remote.typing;	// what is typed so far: read gives it now
		remote.typing.clear();
		detail::wake(remote.near);
	}
	remote.modes = modes & DEFAULT_MODES;
	remote.modes_by = by;
}

void reset_modes_of(const std::uint32_t program)
{
	for (std::uint32_t terminal = TERMINALS; terminal < ALL_TERMINALS; ++terminal) {
		auto &remote = detail::at(terminal);
		const qos::SpinLock::Hold hold{remote.lock};
		if (remote.modes_by == program) {
			remote.modes = DEFAULT_MODES;
			remote.modes_by = programs::NONE;
		}
	}
}

Size size(const std::uint32_t terminal)
{
	auto &remote = detail::at(terminal);
	const qos::SpinLock::Hold hold{remote.lock};
	return remote.size;
}

} // namespace channels::remote_terminals
