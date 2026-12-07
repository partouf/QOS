// The PS/2 keyboard (see qos/kernel/keyboard.h)
#include "qos/kernel/keyboard.h"
#include "qos/kernel/apic.h"
#include "qos/kernel/events.h"
#include "qos/kernel/screen.h"
#include "qos/modules/keyboard.h"
#include "qos/io.h"

#include <cstdint>

// Internal to this file
namespace qos::keyboard::detail {

constexpr std::uint16_t DATA = 0x60;
constexpr std::uint16_t STATUS = 0x64;
constexpr std::uint8_t STATUS_OUTPUT_FULL = 1u << 0;	// a byte waits in DATA
constexpr std::uint32_t DRAIN_LIMIT = 64;

constexpr std::uint8_t BREAK = 0x80;		// set on the code of a released key
constexpr std::uint8_t EXTENDED = 0xE0;		// prefix of the extra keys (arrows, ...)
constexpr std::uint8_t LEFT_SHIFT = 0x2A;
constexpr std::uint8_t RIGHT_SHIFT = 0x36;
constexpr std::uint8_t CTRL = 0x1D;	// left; E0 1D is right
constexpr std::uint8_t ALT = 0x38;	// left; E0 38 is right (AltGr)
constexpr std::uint8_t F1 = 0x3B;	// F2 .. F10 follow
constexpr std::uint8_t PAGE_UP = 0x49;	// E0
constexpr std::uint8_t PAGE_DOWN = 0x51;	// E0
constexpr std::uint8_t TERMINALS = 8;	// channels::TERMINALS
constexpr std::int32_t SCROLL_LINES = 12;	// half a screen

// Set 1 make codes 0x00-0x39 (US layout); 0: no character
constexpr char PLAIN[0x3A] = {
	0, ::keyboard::ESCAPE, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=', '\b', '\t',
	'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']', '\n', 0, 'a', 's',
	'd', 'f', 'g', 'h', 'j', 'k', 'l', ';', '\'', '`', 0, '\\', 'z', 'x', 'c', 'v',
	'b', 'n', 'm', ',', '.', '/', 0, '*', 0, ' ',
};
constexpr char SHIFTED[0x3A] = {
	0, ::keyboard::ESCAPE, '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+', '\b', '\t',
	'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', '{', '}', '\n', 0, 'A', 'S',
	'D', 'F', 'G', 'H', 'J', 'K', 'L', ':', '"', '~', 0, '|', 'Z', 'X', 'C', 'V',
	'B', 'N', 'M', '<', '>', '?', 0, '*', 0, ' ',
};

bool after_extended;	// the previous code was EXTENDED
bool down[256];		// which keys are held: scan code + 128 for E0 keys
std::uint32_t scan_codes;
qos::events::Id topic = qos::events::NONE;

bool is_down(const std::uint8_t key, const bool extended)
{
	return down[key + (extended ? 128 : 0)];
}

// The modifiers held now, and the timer tick: data[1] of every event
std::uint64_t modifiers_and_tick()
{
	std::uint64_t modifiers = 0;
	if (is_down(LEFT_SHIFT, false) || is_down(RIGHT_SHIFT, false)) {
		modifiers |= ::keyboard::SHIFT;
	}
	if (is_down(CTRL, false) || is_down(CTRL, true)) {
		modifiers |= ::keyboard::CTRL;
	}
	if (is_down(ALT, false) || is_down(ALT, true)) {
		modifiers |= ::keyboard::ALT;
	}
	return modifiers | (std::uint64_t{apic::ticks()} << 32);
}

void publish(const std::uint32_t kind, const std::uint64_t data0)
{
	// key: the terminal shown, which the key is for
	qos::events::publish(qos::events::RING0,
		::events::Event{topic, kind, screen::shown_terminal(), 0, {data0, modifiers_and_tick()}});
}

// One scan code from DATA (one waits), read and published; Alt+F1.. and
// Shift+PageUp/PageDown handled here
void take_code()
{
	const std::uint8_t code = inb(DATA);
	++scan_codes;
	if (code == EXTENDED) {
		after_extended = true;
		return;
	}
	const bool extended = after_extended;
	after_extended = false;
	const bool released = (code & BREAK) != 0;
	const std::uint8_t key = code & ~BREAK;
	const std::uint64_t flags = extended ? ::keyboard::EXTENDED : 0;
	if (released) {
		down[key + (extended ? 128 : 0)] = false;
		publish(::keyboard::KEY_UP, key | flags);
		return;
	}
	const bool repeat = is_down(key, extended);
	down[key + (extended ? 128 : 0)] = true;
	publish(::keyboard::KEY_DOWN, key | flags | (repeat ? ::keyboard::REPEAT : 0));
	// the terminals (the module channels): Alt+F1 .. Alt+F8 shows one,
	// Shift+PageUp / PageDown scrolls the shown one by half a screen
	const bool alt = is_down(ALT, false) || is_down(ALT, true);
	const bool shift = is_down(LEFT_SHIFT, false) || is_down(RIGHT_SHIFT, false);
	if (alt && !extended && key >= F1 && key < F1 + TERMINALS) {
		screen::switch_terminal(key - F1);
	} else if (shift && extended && (key == PAGE_UP || key == PAGE_DOWN)) {
		screen::scroll_terminal(key == PAGE_UP ? SCROLL_LINES : -SCROLL_LINES);
	}
	if (extended || key >= sizeof(PLAIN)) {
		return;	// arrows, keypad Enter, F-keys, ...: no character yet
	}
	const char c = is_down(LEFT_SHIFT, false) || is_down(RIGHT_SHIFT, false) ? SHIFTED[key] : PLAIN[key];
	if (c != 0) {
		publish(::keyboard::CHAR, static_cast<std::uint8_t>(c));
	}
}

} // namespace qos::keyboard::detail

using namespace qos::keyboard::detail;

namespace qos::keyboard {

QOS_CALL std::uint8_t init()
{
	for (std::uint32_t i = 0; i < DRAIN_LIMIT && (inb(STATUS) & STATUS_OUTPUT_FULL) != 0; ++i) {
		inb(DATA);	// whatever the BIOS left there: with it unread, no IRQ comes
	}
	topic = qos::events::create_topic(::keyboard::TOPIC, qos::events::RING0, 0);
	if (topic == qos::events::NONE) {
		return 0;
	}
	return apic::route_isa_irq(IRQ);
}

QOS_CALL void handle_interrupt()
{
	if ((inb(STATUS) & STATUS_OUTPUT_FULL) != 0) {	// nothing waits after a spurious IRQ
		take_code();
	}
}

QOS_CALL std::uint32_t scan_code_count()
{
	return scan_codes;
}

} // namespace qos::keyboard
