// The module channels' terminals as text (see terminals.h)
#include "terminals.h"
#include "screen.h"
#include "qos/memory.h"
#include "qos/modules/debug.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace channels::terminals::detail {

Terminal *terminals[TERMINALS];	// made by init()

// Add text to a terminal's lines (its lock held)
void add(Terminal &terminal, const std::string_view text)
{
	for (const char c : text) {
		auto &line = terminal.lines.back();
		switch (c) {
		case '\n':
			terminal.lines.emplace_back();
			if (terminal.lines.size() > MAX_LINES) {
				terminal.lines.pop_front();
			}
			if (terminal.scrolled_back != 0 && terminal.scrolled_back + 1 < terminal.lines.size()) {
				++terminal.scrolled_back;	// the view stays where it is
			}
			break;
		case '\r':
			line.clear();
			break;
		case '\b':
			if (!line.empty()) {
				line.pop_back();
			}
			break;
		case '\f':
			terminal.lines.clear();
			terminal.lines.emplace_back();
			terminal.scrolled_back = 0;
			break;
		default:
			line.push_back(c);
			break;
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
	const qos::SpinLock::Hold hold{terminal->lock};
	detail::add(*terminal, text);
	if (terminal->is_watched) {
		terminal->watched_output += text;
		if (terminal->watched_output.size() > MAX_WATCHED) {
			terminal->watched_output.erase(0, terminal->watched_output.size() - MAX_WATCHED);
		}
	}
	screen::show_written(index, *terminal, text);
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
