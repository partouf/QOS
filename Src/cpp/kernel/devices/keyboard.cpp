// The PS/2 keyboard (see qos/kernel/keyboard.h)
#include "qos/kernel/keyboard.h"
#include "qos/kernel/apic.h"
#include "qos/kernel/events.h"
#include "qos/kernel/screen.h"
#include "qos/spinlock.h"
#include "qos/modules/keyboard.h"
#include "qos/io.h"

#include <atomic>
#include <cstdint>

namespace qos::keyboard::detail {

constexpr std::uint16_t DATA = 0x60;
constexpr std::uint16_t STATUS = 0x64;
constexpr std::uint8_t STATUS_OUTPUT_FULL = 1u << 0;	// a byte waits in DATA
constexpr std::uint8_t STATUS_INPUT_FULL = 1u << 1;	// the controller hasn't taken what was written yet
constexpr std::uint32_t DRAIN_LIMIT = 64;

constexpr std::uint8_t BREAK = 0x80;		// set on the code of a released key
constexpr std::uint8_t EXTENDED = 0xE0;		// prefix of the extra keys (arrows, ...)
constexpr std::uint8_t PAUSE_PREFIX = 0xE1;	// Pause: E1 1D 45 E1 9D C5, no break code of its own
constexpr std::uint32_t PAUSE_CODES = 2;	// codes that follow each E1
constexpr std::uint8_t FAKE_SHIFT = 0x2A;	// E0 2A / E0 AA around some keys (Print Screen): no key
constexpr std::uint8_t FAKE_RIGHT_SHIFT = 0x36;	// the same with the right one
constexpr std::uint8_t SET_LIGHTS = 0xED;	// to the keyboard, then the lights: each answered with TAKEN or AGAIN
constexpr std::uint8_t TAKEN = 0xFA;
constexpr std::uint8_t AGAIN = 0xFE;
constexpr std::uint32_t ANSWER_TICKS = 50;
constexpr std::uint32_t MOST_TRIES = 3;
constexpr std::uint8_t TERMINALS = 8;	// channels::TERMINALS
constexpr std::int32_t SCROLL_LINES = 12;	// half a screen

namespace key = ::keyboard::key;

// Set 1 make codes 0x00-0x58 (no prefix) -> logical key (HID usage); 0: none
constexpr std::uint8_t PLAIN_KEYS[0x59] = {
	0, key::ESCAPE, 0x1E, 0x1F, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, key::DIGIT_0, key::MINUS, key::EQUAL,
	key::BACKSPACE, key::TAB,
	0x14, 0x1A, 0x08, 0x15, 0x17, 0x1C, 0x18, 0x0C, 0x12, 0x13, key::LEFT_BRACKET, key::RIGHT_BRACKET,	// q .. p
	key::ENTER, key::LEFT_CTRL,
	0x04, 0x16, 0x07, 0x09, 0x0A, 0x0B, 0x0D, 0x0E, 0x0F, key::SEMICOLON, key::APOSTROPHE, key::GRAVE,	// a .. l
	key::LEFT_SHIFT, key::BACKSLASH,
	0x1D, 0x1B, 0x06, 0x19, 0x05, 0x11, 0x10, key::COMMA, key::PERIOD, key::SLASH,	// z .. m
	key::RIGHT_SHIFT, key::KEYPAD_ASTERISK, key::LEFT_ALT, key::SPACE, key::CAPS_LOCK,
	0x3A, 0x3B, 0x3C, 0x3D, 0x3E, 0x3F, 0x40, 0x41, 0x42, 0x43,	// F1 .. F10
	key::NUM_LOCK, key::SCROLL_LOCK,
	0x5F, 0x60, 0x61, key::KEYPAD_MINUS, 0x5C, 0x5D, 0x5E, key::KEYPAD_PLUS, 0x59, 0x5A, 0x5B,	// keypad 7 8 9 - 4 5 6 + 1 2 3
	key::KEYPAD_0, key::KEYPAD_PERIOD,
	0, 0, key::NON_US_BACKSLASH, 0x44, key::F12,	// 0x54, 0x55, 0x56, F11, F12
};

// Set 1 make codes after E0 -> logical key; 0: none (and the fake shifts)
std::uint8_t extended_key(const std::uint8_t code)
{
	switch (code) {
	case 0x1C: return key::KEYPAD_ENTER;
	case 0x1D: return key::RIGHT_CTRL;
	case 0x35: return key::KEYPAD_SLASH;
	case 0x37: return key::PRINT_SCREEN;
	case 0x38: return key::RIGHT_ALT;
	case 0x47: return key::HOME;
	case 0x48: return key::UP;
	case 0x49: return key::PAGE_UP;
	case 0x4B: return key::LEFT;
	case 0x4D: return key::RIGHT;
	case 0x4F: return key::END;
	case 0x50: return key::DOWN;
	case 0x51: return key::PAGE_DOWN;
	case 0x52: return key::INSERT;
	case 0x53: return key::DELETE;
	case 0x5B: return key::LEFT_GUI;
	case 0x5C: return key::RIGHT_GUI;
	case 0x5D: return key::MENU;
	default: return key::NONE;
	}
}

// Set 1 make codes after E0 -> special key; 0: none
std::uint8_t special_key(const std::uint8_t code)
{
	namespace special = ::keyboard::special;
	switch (code) {
	case 0x10: return special::PREVIOUS;
	case 0x19: return special::NEXT;
	case 0x20: return special::MUTE;
	case 0x22: return special::PLAY_PAUSE;
	case 0x24: return special::STOP;
	case 0x2E: return special::VOLUME_DOWN;
	case 0x30: return special::VOLUME_UP;
	default: return 0;
	}
}

// The US layout: logical keys 0x00-0x38 -> character, plain and with shift;
// 0: none
constexpr char PLAIN[0x39] = {
	0, 0, 0, 0, 'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h', 'i', 'j', 'k', 'l',
	'm', 'n', 'o', 'p', 'q', 'r', 's', 't', 'u', 'v', 'w', 'x', 'y', 'z', '1', '2',
	'3', '4', '5', '6', '7', '8', '9', '0', '\n', ::keyboard::ESCAPE, '\b', '\t', ' ', '-', '=', '[',
	']', '\\', 0, ';', '\'', '`', ',', '.', '/',
};
constexpr char SHIFTED[0x39] = {
	0, 0, 0, 0, 'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H', 'I', 'J', 'K', 'L',
	'M', 'N', 'O', 'P', 'Q', 'R', 'S', 'T', 'U', 'V', 'W', 'X', 'Y', 'Z', '!', '@',
	'#', '$', '%', '^', '&', '*', '(', ')', '\n', ::keyboard::ESCAPE, '\b', '\t', ' ', '_', '+', '{',
	'}', '|', 0, ':', '"', '~', '<', '>', '?',
};

bool after_extended;	// the previous code was EXTENDED
std::uint32_t pause_codes_left;	// codes of an E1 sequence still to come
bool pause_is_make;	// the E1 sequence is Pause's make (1D 45), not its break (9D C5)
bool down[key::COUNT];	// which keys are held, by logical key
qos::SpinLock lock;	// the state here: the PS/2 handler and key_changed on any processor
std::uint32_t scan_codes;
qos::events::Id topic = qos::events::NONE;
qos::events::Id special_topic = qos::events::NONE;
std::uint32_t special_held;	// the special key that went down last, 0: none is held

// The PS/2 keyboard's lights (lock)
enum class LightsStep : std::uint8_t { NOTHING_SENT, COMMAND_SENT, LIGHTS_SENT };
constexpr std::uint32_t UNKNOWN_LIGHTS = 0xFFFFFFFF;
std::atomic<std::uint32_t> wanted_lights;
std::atomic<std::uint32_t> taken_lights = UNKNOWN_LIGHTS;	// what the keyboard shows
std::uint32_t sent_lights;
LightsStep lights_step = LightsStep::NOTHING_SENT;
std::uint32_t lights_sent_at;	// tick
std::uint32_t lights_tries;	// without success, for tried_lights
std::uint32_t tried_lights = UNKNOWN_LIGHTS;

std::uint8_t ps2_lights(const std::uint32_t lights)
{
	return ((lights & ::keyboard::SCROLL_LOCK_LIGHT) != 0 ? 1u << 0 : 0) | ((lights & ::keyboard::NUM_LOCK_LIGHT) != 0 ? 1u << 1 : 0)
		| ((lights & ::keyboard::CAPS_LOCK_LIGHT) != 0 ? 1u << 2 : 0);
}

// The first byte, unless an answer is still to come
void send_lights()
{
	const auto now = apic::ticks();
	if ((lights_step != LightsStep::NOTHING_SENT && now - lights_sent_at < ANSWER_TICKS) || (inb(STATUS) & STATUS_INPUT_FULL) != 0) {
		return;
	}
	const auto lights = wanted_lights.load();
	if (lights != tried_lights) {
		tried_lights = lights;
		lights_tries = 0;
	}
	if (lights_tries++ == MOST_TRIES) {	// no PS/2 keyboard, or one without lights
		lights_step = LightsStep::NOTHING_SENT;
		taken_lights = lights;
		return;
	}
	outb(DATA, SET_LIGHTS);
	lights_step = LightsStep::COMMAND_SENT;
	lights_sent_at = now;
}

void take_answer(const std::uint8_t answer)
{
	if (answer == TAKEN && lights_step == LightsStep::COMMAND_SENT) {
		sent_lights = wanted_lights;
		outb(DATA, ps2_lights(sent_lights));
		lights_step = LightsStep::LIGHTS_SENT;
		return;
	}
	if (answer == TAKEN && lights_step == LightsStep::LIGHTS_SENT) {
		taken_lights = sent_lights;
	}
	lights_step = LightsStep::NOTHING_SENT;	// after AGAIN the next set_lights starts over
}

bool is_down(const std::uint32_t logical)
{
	return down[logical];
}

// The modifiers held now, and the timer tick: data[1] of every event
std::uint64_t modifiers_and_tick()
{
	std::uint64_t modifiers = 0;
	if (is_down(key::LEFT_SHIFT) || is_down(key::RIGHT_SHIFT)) {
		modifiers |= ::keyboard::SHIFT;
	}
	if (is_down(key::LEFT_CTRL) || is_down(key::RIGHT_CTRL)) {
		modifiers |= ::keyboard::CTRL;
	}
	if (is_down(key::LEFT_ALT) || is_down(key::RIGHT_ALT)) {
		modifiers |= ::keyboard::ALT;
	}
	return modifiers | (std::uint64_t{apic::ticks()} << 32);
}

void publish(const std::uint32_t kind, const std::uint64_t data0, const qos::events::Id on = topic)
{
	// key: the terminal shown, which the key is for
	qos::events::publish(qos::events::RING0,
		::events::Event{on, kind, screen::shown_terminal(), 0, {data0, modifiers_and_tick()}});
}

// A key went down or up: published, with its character; Alt+F1.. and
// Shift+PageUp/PageDown handled here
void key_changed(const std::uint32_t logical, const bool released, const std::uint32_t raw)
{
	const std::uint64_t raw_bits = std::uint64_t{raw} << ::keyboard::RAW_SHIFT;
	if (released) {
		down[logical] = false;
		publish(::keyboard::KEY_UP, logical | raw_bits);
		return;
	}
	const bool repeat = is_down(logical);
	down[logical] = true;
	publish(::keyboard::KEY_DOWN, logical | raw_bits | (repeat ? ::keyboard::REPEAT : 0));
	// the terminals (the module channels): Alt+F1 .. Alt+F8 shows one,
	// Shift+PageUp / PageDown scrolls the shown one by half a screen
	const bool alt = is_down(key::LEFT_ALT) || is_down(key::RIGHT_ALT);
	const bool shift = is_down(key::LEFT_SHIFT) || is_down(key::RIGHT_SHIFT);
	if (alt && logical >= key::F1 && logical < key::F1 + TERMINALS) {
		screen::switch_terminal(logical - key::F1);
	} else if (shift && (logical == key::PAGE_UP || logical == key::PAGE_DOWN)) {
		screen::scroll_terminal(logical == key::PAGE_UP ? SCROLL_LINES : -SCROLL_LINES);
	}
	char c = 0;
	if (logical < sizeof(PLAIN)) {
		c = shift ? SHIFTED[logical] : PLAIN[logical];
	} else if (logical == key::KEYPAD_ASTERISK) {
		c = '*';	// the one keypad key with a character (channels makes the others': Docs/Numpad.md)
	}
	if (c != 0) {
		publish(::keyboard::CHAR, static_cast<std::uint8_t>(c));
	}
}

void special_changed(const std::uint32_t special, const bool released, const std::uint32_t raw)
{
	const std::uint64_t raw_bits = std::uint64_t{raw} << ::keyboard::RAW_SHIFT;
	if (released) {
		if (special_held == special) {
			special_held = 0;
		}
		publish(::keyboard::KEY_UP, special | raw_bits, special_topic);
		return;
	}
	const bool repeat = special_held == special;
	special_held = special;
	publish(::keyboard::KEY_DOWN, special | raw_bits | (repeat ? ::keyboard::REPEAT : 0), special_topic);
}

// One scan code from DATA (one waits), read and turned into a key
void take_code()
{
	const std::uint8_t code = inb(DATA);
	if (code == TAKEN || code == AGAIN) {
		take_answer(code);
		return;
	}
	++scan_codes;
	if (pause_codes_left != 0) {	// inside Pause's E1 sequence
		if (pause_codes_left == PAUSE_CODES) {
			pause_is_make = (code & BREAK) == 0;
		}
		if (--pause_codes_left == 0 && pause_is_make) {
			key_changed(key::PAUSE, false, 0xE145);
			key_changed(key::PAUSE, true, 0xE1C5);	// Pause has no break of its own
		}
		return;
	}
	if (code == PAUSE_PREFIX) {
		pause_codes_left = PAUSE_CODES;
		return;
	}
	if (code == EXTENDED) {
		after_extended = true;
		return;
	}
	const bool extended = after_extended;
	after_extended = false;
	const bool released = (code & BREAK) != 0;
	const std::uint8_t make = code & ~BREAK;
	if (extended && (make == FAKE_SHIFT || make == FAKE_RIGHT_SHIFT)) {
		return;
	}
	if (const auto special = extended ? special_key(make) : 0; special != 0) {
		special_changed(special, released, 0xE000u | code);
		return;
	}
	const std::uint32_t logical = extended ? extended_key(make) : make < sizeof(PLAIN_KEYS) ? PLAIN_KEYS[make] : key::NONE;
	key_changed(logical, released, (extended ? 0xE000u : 0u) | code);
}

} // namespace qos::keyboard::detail

using namespace qos::keyboard::detail;

namespace qos::keyboard {

QOS_CALL std::uint8_t init()
{
	for (std::uint32_t i = 0; i < DRAIN_LIMIT && (inb(STATUS) & STATUS_OUTPUT_FULL) != 0; ++i) {
		inb(DATA);	// whatever the BIOS left there: with it unread, no IRQ comes
	}
	topic = qos::events::create_topic(::keyboard::TOPIC, qos::events::RING0, qos::events::OWN_TERMINAL);
	special_topic = qos::events::create_topic(::keyboard::SPECIAL_TOPIC, qos::events::RING0, 0);
	if (topic == qos::events::NONE || special_topic == qos::events::NONE) {
		return 0;
	}
	return apic::route_isa_irq(IRQ);
}

QOS_CALL void handle_interrupt()
{
	const qos::SpinLock::Hold hold{lock};
	if ((inb(STATUS) & STATUS_OUTPUT_FULL) != 0) {	// nothing waits after a spurious IRQ
		take_code();
	}
}

QOS_CALL std::uint32_t scan_code_count()
{
	return scan_codes;
}

QOS_CALL void key_changed(const std::uint32_t logical, const bool released)
{
	if (logical >= key::COUNT || topic == qos::events::NONE) {
		return;
	}
	const qos::SpinLock::Hold hold{lock};
	detail::key_changed(logical, released, 0);
}

QOS_CALL void set_lights(const std::uint32_t lights)
{
	wanted_lights = lights;
	if (taken_lights == lights) {
		return;
	}
	const qos::SpinLock::Hold hold{lock};
	send_lights();
}

QOS_CALL std::uint32_t lights()
{
	return wanted_lights;
}

QOS_CALL void special_changed(const std::uint32_t special, const bool released)
{
	if (special > ::keyboard::KEY || special_topic == qos::events::NONE) {
		return;
	}
	const qos::SpinLock::Hold hold{lock};
	detail::special_changed(special, released, 0);
}

} // namespace qos::keyboard
