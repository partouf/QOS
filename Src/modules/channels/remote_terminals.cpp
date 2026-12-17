// The module channels' remote terminals (see remote_terminals.h)
#include "remote_terminals.h"

#include "connections.h"
#include "input.h"
#include "streams.h"

#include "qos/memory.h"
#include "qos/spinlock.h"
#include "qos/modules/programs.h"
#include "qos/modules/uptime.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace channels::remote_terminals::detail {

constexpr std::size_t MOST_WAITING = 16 * 1024;	// written and not taken
constexpr std::size_t MOST_TYPED = 4096;	// typed and not read
constexpr std::size_t MOST_TYPING = 255;	// in one line
constexpr std::uint32_t WAIT_FOR_INPUT = 10000;	// microseconds: nobody types faster
constexpr std::uint32_t WAIT_FOR_ROOM = 1000;

struct Remote {
	std::uint32_t owner = programs::NONE;	// NONE: closed
	Size size{};
	std::uint32_t modes = DEFAULT_MODES;
	std::string written;	// and not taken yet
	std::string typed;	// and not read yet
	std::string typing;	// canonical: the line so far
	bool has_end = false;	// canonical: Ctrl+D on an empty line, for one read
	char last_written = 0;
	qos::SpinLock lock;	// the last one taken: it is never held while taking another
};

Remote *remotes[REMOTE_TERMINALS];	// made by init: no global constructors

Remote &at(const std::uint32_t terminal) { return *remotes[terminal - TERMINALS]; }

// What QOS's terminals show for the characters from 0x80 on (the VGA's,
// code page 437: lines, blocks, accents), in Unicode
constexpr std::uint16_t UPPER_HALF[] = {
	0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7,
	0x00EA, 0x00EB, 0x00E8, 0x00EF, 0x00EE, 0x00EC, 0x00C4, 0x00C5,
	0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9,
	0x00FF, 0x00D6, 0x00DC, 0x00A2, 0x00A3, 0x00A5, 0x20A7, 0x0192,
	0x00E1, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA, 0x00BA,
	0x00BF, 0x2310, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB,
	0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556,
	0x2555, 0x2563, 0x2551, 0x2557, 0x255D, 0x255C, 0x255B, 0x2510,
	0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F,
	0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x2567,
	0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256B,
	0x256A, 0x2518, 0x250C, 0x2588, 0x2584, 0x258C, 0x2590, 0x2580,
	0x03B1, 0x00DF, 0x0393, 0x03C0, 0x03A3, 0x03C3, 0x00B5, 0x03C4,
	0x03A6, 0x0398, 0x03A9, 0x03B4, 0x221E, 0x03C6, 0x03B5, 0x2229,
	0x2261, 0x00B1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00F7, 0x2248,
	0x00B0, 0x2219, 0x00B7, 0x221A, 0x207F, 0x00B2, 0x25A0, 0x00A0,
};
static_assert(sizeof(UPPER_HALF) / sizeof(UPPER_HALF[0]) == 128);

// Lock held from here on

void add_utf_8(std::string &text, const std::uint16_t character)
{
	constexpr std::uint16_t LOW_BITS = 0x3F;
	if (character < 0x800) {
		text += static_cast<char>(0xC0 | character >> 6);
	} else {
		text += static_cast<char>(0xE0 | character >> 12);
		text += static_cast<char>(0x80 | (character >> 6 & LOW_BITS));
	}
	text += static_cast<char>(0x80 | (character & LOW_BITS));
}

// As the far side's terminal, an xterm, needs it: it doesn't go to the
// start of the line by itself, knows no new page, and takes UTF-8
void add_written(Remote &remote, const char c)
{
	if (c == '\n' && remote.last_written != '\r') {
		remote.written += '\r';
	}
	if (c == '\f') {
		remote.written += "\x1B[2J\x1B[H";
	} else if (const auto byte = static_cast<std::uint8_t>(c); byte >= 0x80) {
		add_utf_8(remote.written, UPPER_HALF[byte - 0x80]);
	} else {
		remote.written += c;
	}
	remote.last_written = c;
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
		remote.written.clear();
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
		if (remote.typed.size() + remote.typing.size() >= detail::MOST_TYPED) {
			break;	// the rest when some of it was read
		}
		if ((remote.modes & MODE_CANONICAL) != 0) {
			detail::type_in_line(remote, c);
		} else {
			detail::type_raw(remote, c);
		}
		++taken;
	}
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
	remote.written.erase(0, count);
	return count;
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
		}
		if (done == data.size()) {
			return done;
		}
		uptime::nap(detail::WAIT_FOR_ROOM);
		streams::forget_ended();	// the owner, perhaps
	}
}

std::uint32_t read(const std::uint32_t terminal, const std::span<char> data, const std::uint32_t milliseconds)
{
	if (data.empty()) {
		return 0;
	}
	auto &remote = detail::at(terminal);
	const auto start = uptime::milliseconds();
	for (;;) {
		{
			const qos::SpinLock::Hold hold{remote.lock};
			if (!remote.typed.empty()) {
				const auto count = std::min(remote.typed.size(), data.size());
				memcpy(data.data(), remote.typed.data(), count);
				remote.typed.erase(0, count);
				return count;
			}
			if (remote.has_end || remote.owner == programs::NONE) {
				remote.has_end = false;
				return 0;
			}
		}
		if (milliseconds != input::NO_TIME_LIMIT && uptime::milliseconds() - start >= milliseconds) {
			return 0;
		}
		uptime::nap(detail::WAIT_FOR_INPUT);
		streams::forget_ended();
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

void set_mode(const std::uint32_t terminal, const std::uint32_t modes)
{
	auto &remote = detail::at(terminal);
	const qos::SpinLock::Hold hold{remote.lock};
	if ((modes & MODE_CANONICAL) == 0) {
		remote.typed += remote.typing;	// what is typed so far: read gives it now
		remote.typing.clear();
	}
	remote.modes = modes & DEFAULT_MODES;
}

Size size(const std::uint32_t terminal)
{
	auto &remote = detail::at(terminal);
	const qos::SpinLock::Hold hold{remote.lock};
	return remote.size;
}

} // namespace channels::remote_terminals
