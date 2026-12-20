// The module channels' input (see input.h)
#include "input.h"
#include "connections.h"
#include "key_sequences.h"
#include "terminals.h"
#include "qos/memory.h"
#include "qos/spinlock.h"
#include "qos/modules/events.h"
#include "qos/modules/programs.h"
#include "qos/modules/keyboard.h"
#include "qos/modules/uptime.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace channels::input::detail {

constexpr std::size_t MAX_TYPING = 255;	// characters in one line
constexpr std::size_t MAX_TYPED = 4096;	// typed and not read yet: more is dropped
constexpr std::uint32_t KEY_WAIT_MICROSECONDS = 10000;	// between two looks: nobody types faster, and none is lost

// One terminal's input (input_lock)
struct TerminalInput {
	std::string typing;	// canonical: the line being typed
	std::string typed;	// what read gives: lines ended with Enter, or raw bytes
	std::uint32_t modes = DEFAULT_MODES;
	std::uint32_t modes_by = programs::NONE;	// who set them, NONE: nobody (the defaults)
	// the last key pressed, for the CHAR event that follows it (KEY_DOWN and
	// CHAR come apart): kept in both modes, since the mode can change
	// between the two (a program switching to raw as a key is typed)
	std::uint32_t last_key = 0;
	std::uint32_t last_modifiers = 0;
	bool last_key_sent = true;	// its bytes are in already (or it was typed): the CHAR after it is dropped
};

TerminalInput *inputs[TERMINALS];	// made by init()
std::uint32_t keys_mailbox;	// keyboard::TOPIC
qos::SpinLock input_lock;	// the mailbox and every TerminalInput

// One typed character into a canonical terminal's line, echoed
void type(const std::uint32_t index, const char c)
{
	auto &input = *inputs[index];
	if (c == '\n') {
		if (input.typed.size() + input.typing.size() < MAX_TYPED) {
			input.typed += input.typing;
			input.typed += '\n';
		}
		input.typing.clear();
		terminals::output(index, "\n");
	} else if (c == '\b') {
		if (!input.typing.empty()) {
			input.typing.pop_back();
			terminals::output(index, "\b \b");	// back, blank, back
		}
	} else if ((c >= ' ' && c <= '~') || c == '\t') {
		if (input.typing.size() < MAX_TYPING) {
			input.typing.push_back(c);
			terminals::output(index, std::string_view{&c, 1});
		}
	}
}

// Bytes into a raw terminal's input: Enter's '\r' as '\n' with
// MODE_CR_TO_NL, printable ones echoed with MODE_ECHO
void add_raw(const std::uint32_t index, const std::string_view bytes)
{
	auto &input = *inputs[index];
	for (char c : bytes) {
		if (input.typed.size() >= MAX_TYPED) {
			return;
		}
		if (c == '\r' && (input.modes & MODE_CR_TO_NL) != 0) {
			c = '\n';
		}
		input.typed += c;
		if ((input.modes & MODE_ECHO) != 0 && ((c >= ' ' && c <= '~') || c == '\n')) {
			terminals::output(index, std::string_view{&c, 1});
		}
	}
}

// What QOS keeps for itself: Alt+F1 .. Alt+F8 (terminals), Shift+PageUp /
// PageDown (scrollback)
bool is_kept_by_qos(const std::uint32_t key, const std::uint32_t modifiers)
{
	return ((modifiers & keyboard::ALT) != 0 && key >= keyboard::key::F1 && key < keyboard::key::F1 + TERMINALS)
		|| ((modifiers & keyboard::SHIFT) != 0
			&& (key == keyboard::key::PAGE_UP || key == keyboard::key::PAGE_DOWN));
}

// What the output side switched for the keys (DECCKM: arrows, Home, End as ESC O x)
qos::channels::keys::Modes key_modes_of(const std::uint32_t index)
{
	return {.application_cursor = terminals::is_application_cursor(index)};
}

// A key event for a terminal in raw mode: its bytes, as an xterm sends them.
// A KEY_DOWN whose key sends bytes by itself (arrows, Enter, Ctrl+letter)
// sends them; one that types a character waits for the CHAR after it
void raw_key(const std::uint32_t index, const events::Event &event)
{
	auto &input = *inputs[index];
	std::string bytes;
	if (event.kind == keyboard::KEY_DOWN) {
		input.last_key = keyboard::key_of(event.data[0]);
		input.last_modifiers = keyboard::modifiers(event.data[1]);
		input.last_key_sent = is_kept_by_qos(input.last_key, input.last_modifiers)
			|| qos::channels::keys::sequence(input.last_key, input.last_modifiers, 0, key_modes_of(index), bytes);
	} else if (event.kind == keyboard::CHAR && !input.last_key_sent) {
		input.last_key_sent = true;
		qos::channels::keys::sequence(input.last_key, input.last_modifiers, keyboard::character(event.data[0]),
			key_modes_of(index), bytes);
	}
	add_raw(index, bytes);
}

// The keys pressed since, each for the terminal shown when it was typed
void take_keys()
{
	events::Event event{};
	while (events::receive(keys_mailbox, event)) {
		if (event.key >= TERMINALS || !connections::has_reader(event.key)) {
			continue;
		}
		auto &input = *inputs[event.key];
		if ((input.modes & MODE_CANONICAL) == 0) {
			raw_key(event.key, event);
		} else if (event.kind == keyboard::KEY_DOWN) {
			input.last_key = keyboard::key_of(event.data[0]);
			input.last_modifiers = keyboard::modifiers(event.data[1]);
			input.last_key_sent = false;	// its CHAR types it
		} else if (event.kind == keyboard::CHAR && !input.last_key_sent) {
			input.last_key_sent = true;
			type(event.key, keyboard::character(event.data[0]));
		}
	}
}

} // namespace channels::input::detail

namespace channels::input {

bool init()
{
	for (auto &input : detail::inputs) {
		input = new detail::TerminalInput;
	}
	detail::keys_mailbox = events::new_mailbox();
	return detail::keys_mailbox != events::NONE
		&& events::subscribe(detail::keys_mailbox, events::find_topic(keyboard::TOPIC), events::ANY) != events::NONE;
}

std::uint32_t read(const std::uint32_t terminal, const std::span<char> data, const std::uint32_t milliseconds)
{
	if (data.empty() || terminal >= TERMINALS) {
		return 0;
	}
	auto &input = *detail::inputs[terminal];
	const auto start = uptime::milliseconds();
	for (;;) {
		{
			const qos::SpinLock::Hold hold{detail::input_lock};
			detail::take_keys();
			if (!input.typed.empty()) {
				const auto count = input.typed.size() < data.size() ? input.typed.size() : data.size();
				memcpy(data.data(), input.typed.data(), count);
				input.typed.erase(0, count);
				return count;
			}
		}
		if (milliseconds != NO_TIME_LIMIT && uptime::milliseconds() - start >= milliseconds) {
			return 0;
		}
		uptime::nap(detail::KEY_WAIT_MICROSECONDS);	// keys come in on the boot processor; on a shared core the others run meanwhile
	}
}

std::uint32_t available(const std::uint32_t terminal)
{
	const qos::SpinLock::Hold hold{detail::input_lock};
	detail::take_keys();
	return static_cast<std::uint32_t>(detail::inputs[terminal]->typed.size());
}

std::uint32_t mode(const std::uint32_t terminal)
{
	const qos::SpinLock::Hold hold{detail::input_lock};
	return detail::inputs[terminal]->modes;
}

void set_mode(const std::uint32_t terminal, const std::uint32_t modes, const std::uint32_t by)
{
	auto &input = *detail::inputs[terminal];
	const qos::SpinLock::Hold hold{detail::input_lock};
	if ((modes & MODE_CANONICAL) == 0 && (input.modes & MODE_CANONICAL) != 0) {
		input.typed += input.typing;	// what is typed so far: read gives it now
		input.typing.clear();
	}
	input.modes = modes & DEFAULT_MODES;
	input.modes_by = by;
	terminals::set_newline_returns(terminal, (modes & MODE_NL_TO_CRNL) != 0);	// the output side's
}

void reset_modes_of(const std::uint32_t program)
{
	const qos::SpinLock::Hold hold{detail::input_lock};
	for (std::uint32_t terminal = 0; terminal < TERMINALS; ++terminal) {
		auto *input = detail::inputs[terminal];
		if (input != nullptr && input->modes_by == program) {
			input->modes = DEFAULT_MODES;
			input->modes_by = programs::NONE;
			terminals::set_newline_returns(terminal, true);
		}
	}
}

bool inject(const std::uint32_t terminal, const std::span<const char> text)
{
	if (terminal >= TERMINALS || detail::inputs[terminal] == nullptr) {
		return false;
	}
	auto &input = *detail::inputs[terminal];
	const qos::SpinLock::Hold hold{detail::input_lock};
	if (input.typed.size() + text.size() >= detail::MAX_TYPED) {
		return false;
	}
	if ((input.modes & MODE_CANONICAL) == 0) {	// raw: the bytes as they are
		std::string bytes;
		for (std::size_t i = 0; i < text.size(); ++i) {
			bytes += text[i];
			if (text[i] == '\r' && i + 1 < text.size() && (text[i + 1] == '\n' || text[i + 1] == '\0')) {
				++i;	// a client's Enter: "\r\n" or "\r\0" is one '\r'
			}
		}
		const auto had_echo = input.modes & MODE_ECHO;
		input.modes &= ~MODE_ECHO;	// the client shows what it sends itself
		detail::add_raw(terminal, bytes);
		input.modes |= had_echo;
		return true;
	}
	for (const char c : text) {
		if (c != '\r') {	// "\r\n" from a client: lines end at '\n'
			input.typed += c;
		}
	}
	if (!input.typed.empty() && input.typed.back() != '\n') {
		input.typed += '\n';	// what came is a whole line
	}
	return true;
}

} // namespace channels::input
