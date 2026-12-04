// The PS/2 keyboard (see qos/kernel/keyboard.h)
#include "qos/kernel/keyboard.h"
#include "qos/kernel/apic.h"
#include "qos/io.h"
#include "qos/vga.h"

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

// Set 1 make codes 0x00-0x39 (US layout); 0: no character (Backspace and
// Tab too: vga_putchar doesn't handle them yet)
constexpr char PLAIN[0x3A] = {
	0, 0, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=', 0, 0,
	'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']', '\n', 0, 'a', 's',
	'd', 'f', 'g', 'h', 'j', 'k', 'l', ';', '\'', '`', 0, '\\', 'z', 'x', 'c', 'v',
	'b', 'n', 'm', ',', '.', '/', 0, '*', 0, ' ',
};
constexpr char SHIFTED[0x3A] = {
	0, 0, '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+', 0, 0,
	'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', '{', '}', '\n', 0, 'A', 'S',
	'D', 'F', 'G', 'H', 'J', 'K', 'L', ':', '"', '~', 0, '|', 'Z', 'X', 'C', 'V',
	'B', 'N', 'M', '<', '>', '?', 0, '*', 0, ' ',
};

bool left_shift_down;
bool right_shift_down;
bool after_extended;	// the previous code was EXTENDED
std::uint32_t scan_codes;

} // namespace qos::keyboard::detail

using namespace qos::keyboard::detail;

namespace qos::keyboard {

QOS_CALL std::uint8_t init()
{
	for (std::uint32_t i = 0; i < DRAIN_LIMIT && (inb(STATUS) & STATUS_OUTPUT_FULL) != 0; ++i) {
		inb(DATA);	// whatever the BIOS left there: with it unread, no IRQ comes
	}
	return apic::route_isa_irq(IRQ);
}

QOS_CALL void handle_interrupt()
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
	if (key == LEFT_SHIFT && !extended) {
		left_shift_down = !released;
		return;
	}
	if (key == RIGHT_SHIFT && !extended) {
		right_shift_down = !released;
		return;
	}
	if (released || extended || key >= sizeof(PLAIN)) {
		return;	// arrows, keypad Enter, ...: not yet
	}
	const char c = left_shift_down || right_shift_down ? SHIFTED[key] : PLAIN[key];
	if (c != 0) {
		vga_putchar(c);
	}
}

QOS_CALL std::uint32_t scan_code_count()
{
	return scan_codes;
}

} // namespace qos::keyboard
