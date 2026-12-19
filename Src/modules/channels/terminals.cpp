// The module channels' terminals (see terminals.h)
#include "terminals.h"
#include "input.h"
#include "screen.h"
#include "qos/memory.h"
#include "qos/modules/debug.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace channels::terminals::detail {

Terminal *terminals[TERMINALS];	// made by init()

// What the emulator let scroll off the top into the scrollback (the lock
// held); a view that is scrolled back stays where it is
void keep_scrolled_off(Terminal &terminal)
{
	for (auto &row : terminal.grid.take_scrolled_off()) {
		terminal.scrollback.push_back(std::move(row));
		if (terminal.scrollback.size() > MAX_LINES) {
			terminal.scrollback.pop_front();
		} else if (terminal.scrolled_back != 0) {
			++terminal.scrolled_back;
		}
	}
}

} // namespace channels::terminals::detail

namespace channels::terminals {

bool init()
{
	for (auto &terminal : detail::terminals) {
		terminal = new Terminal;
	}
	return true;
}

Terminal *get(const std::uint32_t index)
{
	return index < TERMINALS ? detail::terminals[index] : nullptr;
}

void write(const std::uint32_t index, const std::string_view text)
{
	auto *terminal = get(index);
	if (terminal == nullptr) {
		return;
	}
	std::string replies;
	{
		const qos::SpinLock::Hold hold{terminal->lock};
		terminal->grid.write(text);
		detail::keep_scrolled_off(*terminal);
		__atomic_store_n(&terminal->is_application_cursor, terminal->grid.is_application_cursor(), __ATOMIC_RELEASE);
		replies = terminal->grid.take_replies();
		if (terminal->is_watched) {
			terminal->watched_output += text;
			if (terminal->watched_output.size() > MAX_WATCHED) {
				terminal->watched_output.erase(0, terminal->watched_output.size() - MAX_WATCHED);
			}
		}
		screen::show_written(index, *terminal);
	}
	if (!replies.empty()) {	// after the lock: input's is taken before a terminal's
		static_cast<void>(input::inject(index, replies));
	}
}

void resize_all(const std::uint32_t columns, const std::uint32_t rows)
{
	for (std::uint32_t index = 0; index < TERMINALS; ++index) {
		auto &terminal = *get(index);
		const qos::SpinLock::Hold hold{terminal.lock};
		terminal.grid.resize(columns, rows);
		detail::keep_scrolled_off(terminal);
	}
}

void set_newline_returns(const std::uint32_t index, const bool is_on)
{
	auto *terminal = get(index);
	if (terminal == nullptr) {
		return;
	}
	const qos::SpinLock::Hold hold{terminal->lock};
	terminal->grid.set_newline_returns(is_on);
}

bool is_application_cursor(const std::uint32_t index)
{
	const auto *terminal = get(index);
	return terminal != nullptr && __atomic_load_n(&terminal->is_application_cursor, __ATOMIC_ACQUIRE);
}

void output(const std::uint32_t index, const std::string_view text)
{
	if (index == 0) {
		debug::print(text);
	} else {
		write(index, text);
	}
}

bool watch(const std::uint32_t index)
{
	auto *terminal = get(index);
	if (terminal == nullptr) {
		return false;
	}
	const qos::SpinLock::Hold hold{terminal->lock};
	terminal->is_watched = true;
	return true;
}

std::uint32_t take_output(const std::uint32_t index, const std::span<char> out)
{
	auto *terminal = get(index);
	if (terminal == nullptr) {
		return 0;
	}
	const qos::SpinLock::Hold hold{terminal->lock};
	const auto count = terminal->watched_output.size() < out.size() ? terminal->watched_output.size() : out.size();
	memcpy(out.data(), terminal->watched_output.data(), count);
	terminal->watched_output.erase(0, count);
	return count;
}

} // namespace channels::terminals
