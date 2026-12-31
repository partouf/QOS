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
#include "qos/modules/threads.h"
#include "qos/modules/uptime.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace channels::input::detail {

constexpr std::size_t MAX_TYPING = 255;	// characters in one line
constexpr std::size_t MAX_TYPED = 4096;	// typed and not read yet: more is dropped
// Text that came another way than by a key (inject), key: the terminal;
// for the mailboxes here only, it wakes the reader
constexpr std::string_view TYPED_TOPIC = "channels.typed";
constexpr std::uint32_t TYPED = 1;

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
	std::uint32_t mailbox = events::NONE;	// keyboard::TOPIC's and TYPED_TOPIC's events for this terminal
	bool is_num_lock_on = true;	// of this terminal: switched by the key while it is shown
	bool last_key_sent = true;	// its bytes are in already (or it was typed): the CHAR after it is dropped
};

TerminalInput *inputs[TERMINALS];	// made by init()
std::uint32_t keys_topic;	// keyboard::TOPIC
std::uint32_t typed_topic;	// TYPED_TOPIC
qos::SpinLock input_lock;	// every TerminalInput and its mailbox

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

// DECCKM (arrows, Home, End as ESC O x), which the output side switches, and Num Lock
qos::channels::keys::Modes key_modes_of(const std::uint32_t index)
{
	return {.application_cursor = terminals::is_application_cursor(index), .is_num_lock_on = inputs[index]->is_num_lock_on};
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

// The keys pressed since while terminal index was shown; dropped if no
// program reads it
void take_keys(const std::uint32_t index)
{
	auto &input = *inputs[index];
	events::Event event{};
	while (events::receive(input.mailbox, event)) {
		if (event.topic != keys_topic) {
			continue;
		}
		if (event.kind == keyboard::KEY_DOWN && keyboard::key_of(event.data[0]) == keyboard::key::NUM_LOCK
			&& (event.data[0] & keyboard::REPEAT) == 0) {
			input.is_num_lock_on = !input.is_num_lock_on;	// also when nobody reads
		}
		if (!connections::has_reader(index)) {
			continue;
		}
		if ((input.modes & MODE_CANONICAL) == 0) {
			raw_key(index, event);
		} else if (event.kind == keyboard::KEY_DOWN) {
			input.last_key = keyboard::key_of(event.data[0]);
			input.last_modifiers = keyboard::modifiers(event.data[1]);
			const char keypad = qos::channels::keys::keypad_character(input.last_key, input.last_modifiers, input.is_num_lock_on);
			input.last_key_sent = keypad != 0;	// else its CHAR types it
			if (keypad != 0) {
				type(index, keypad);
			}
		} else if (event.kind == keyboard::CHAR && !input.last_key_sent) {
			input.last_key_sent = true;
			type(index, keyboard::character(event.data[0]));
		}
	}
}

// Input without a key (input_lock held): whoever waits for it looks
void wake_reader(const std::uint32_t index)
{
	static_cast<void>(events::publish(events::Event{typed_topic, TYPED, index, 0, {}}));
}

// What read() gives now (input_lock held): up to data's size, 0 if nothing
std::uint32_t take_typed(const std::uint32_t index, const std::span<char> data)
{
	take_keys(index);
	auto &input = *inputs[index];
	const auto count = input.typed.size() < data.size() ? input.typed.size() : data.size();
	memcpy(data.data(), input.typed.data(), count);
	input.typed.erase(0, count);
	return count;
}

} // namespace channels::input::detail

namespace channels::input {

bool init()
{
	detail::keys_topic = events::find_topic(keyboard::TOPIC);
	detail::typed_topic = events::create_topic(detail::TYPED_TOPIC, events::MODULES_ONLY | events::MERGE);
	for (std::uint32_t terminal = 0; terminal < TERMINALS; ++terminal) {
		auto *input = new detail::TerminalInput;
		input->mailbox = events::new_mailbox();
		if (events::subscribe(input->mailbox, detail::keys_topic, terminal) == events::NONE
			|| events::subscribe(input->mailbox, detail::typed_topic, terminal) == events::NONE) {
			return false;
		}
		detail::inputs[terminal] = input;
	}
	return true;
}

void take_keys()
{
	for (std::uint32_t terminal = 0; terminal < TERMINALS; ++terminal) {
		const qos::SpinLock::Hold hold{detail::input_lock};
		detail::take_keys(terminal);
	}
}

std::uint32_t read(const std::uint32_t terminal, const std::span<char> data, const std::uint32_t milliseconds)
{
	if (data.empty() || terminal >= TERMINALS) {
		return 0;
	}
	constexpr std::uint32_t LONGEST_MS = 4000000;	// in microseconds still a 32-bit number
	const auto mailbox = detail::inputs[terminal]->mailbox;
	const auto start = uptime::milliseconds();
	bool is_prepared = false;	// the look after preparing decides: what comes later wakes
	for (;;) {
		std::uint32_t count = 0;
		{
			const qos::SpinLock::Hold hold{detail::input_lock};
			count = detail::take_typed(terminal, data);
		}
		const auto waited = uptime::milliseconds() - start;
		if (count != 0 || (milliseconds != NO_TIME_LIMIT && waited >= milliseconds)) {
			if (is_prepared) {
				threads::cancel_wake();
			}
			return count;
		}
		if (!is_prepared) {
			is_prepared = events::prepare_wait(mailbox);
			if (!is_prepared) {
				return 0;	// the program is being ended
			}
			continue;
		}
		const auto left = milliseconds == NO_TIME_LIMIT ? 0 : milliseconds - waited;	// 0: no limit
		static_cast<void>(threads::wait_for_wake((left < LONGEST_MS ? left : LONGEST_MS) * 1000));
		is_prepared = false;
	}
}

std::uint32_t available(const std::uint32_t terminal)
{
	const qos::SpinLock::Hold hold{detail::input_lock};
	detail::take_keys(terminal);
	return static_cast<std::uint32_t>(detail::inputs[terminal]->typed.size());
}

bool is_num_lock_on(const std::uint32_t terminal)
{
	const qos::SpinLock::Hold hold{detail::input_lock};
	detail::take_keys(terminal);
	return detail::inputs[terminal]->is_num_lock_on;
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
		detail::wake_reader(terminal);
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
		detail::wake_reader(terminal);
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
	detail::wake_reader(terminal);
	return true;
}

} // namespace channels::input
