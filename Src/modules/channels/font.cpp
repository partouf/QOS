// The VGA's font (see font.h). In text mode the VGA keeps it in plane 2 of
// its memory, 32 bytes a character; for reading it, that plane is brought to
// 0xA0000 for a moment instead of the text.
#include "font.h"

#include "qos/interrupts.h"
#include "qos/io.h"
#include "qos/memory.h"

#include <cstdint>
#include <iterator>

namespace channels::font::detail {

constexpr std::uint32_t CHARACTERS = 256;
std::uint8_t rows[CHARACTERS][MOST_ROWS];
std::uint32_t used_rows;

// A register behind an index port, its data port the next one
struct Register {
	std::uint16_t port;
	std::uint8_t index;
};

std::uint8_t exchange(const Register which, const std::uint8_t value)
{
	qos::outb(which.port, which.index);
	const auto before = qos::inb(which.port + 1);
	qos::outb(which.port + 1, value);
	return before;
}

constexpr std::uint16_t SEQUENCER = 0x3C4;
constexpr std::uint16_t GRAPHICS = 0x3CE;
constexpr std::uint16_t CONTROLLER = 0x3D4;

struct Change {
	Register which;
	std::uint8_t value;
};
constexpr Change TO_FONT[] = {
	{{SEQUENCER, 0x04}, 0x06},	// one plane after the other, not odd and even
	{{GRAPHICS, 0x04}, 0x02},	// read plane 2
	{{GRAPHICS, 0x05}, 0x00},	// as it is
	{{GRAPHICS, 0x06}, 0x04},	// 64KB at 0xA0000
};

} // namespace channels::font::detail

namespace channels::font {

void load()
{
	constexpr std::uint8_t MAXIMUM_ROW = 0x09;	// the CRT controller's: a letter's last row in bits 0-4
	constexpr std::uint8_t MAXIMUM_ROW_BITS = 0x1F;
	const qos::interrupts::Off off;
	qos::outb(detail::CONTROLLER, MAXIMUM_ROW);
	detail::used_rows = (qos::inb(detail::CONTROLLER + 1) & MAXIMUM_ROW_BITS) + 1u;
	std::uint8_t before[std::size(detail::TO_FONT)];
	for (std::uint32_t i = 0; i < std::size(detail::TO_FONT); ++i) {
		before[i] = detail::exchange(detail::TO_FONT[i].which, detail::TO_FONT[i].value);
	}
	const auto *plane = reinterpret_cast<const volatile std::uint8_t *>(qos::low_memory(0xA0000));
	for (auto &character : detail::rows) {
		for (auto &row : character) {
			row = *plane++;
		}
	}
	for (std::uint32_t i = std::size(detail::TO_FONT); i-- > 0;) {
		detail::exchange(detail::TO_FONT[i].which, before[i]);
	}
}

std::uint32_t height()
{
	return detail::used_rows;
}

const std::uint8_t *rows_of(const std::uint8_t character)
{
	return detail::rows[character];
}

} // namespace channels::font
