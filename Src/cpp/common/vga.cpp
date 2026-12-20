// VGA text output, protected mode (see qos/vga.h)
#include "qos/vga.h"
#include "qos/uart.h"
#include "qos/io.h"
#include "qos/memory.h"

#include <cstdint>

namespace qos::vga::detail {

constexpr std::uintptr_t VGA_TEXT_BASE = qos::low_memory(0xB8000);
constexpr std::uint32_t VGA_COLS = 80;
constexpr std::uint32_t VGA_ROWS = 25;

constexpr std::uint16_t VGA_CRTC_INDEX = 0x3D4;
constexpr std::uint16_t VGA_CRTC_DATA = 0x3D5;
constexpr std::uint8_t CRTC_CURSOR_HIGH = 0x0E;
constexpr std::uint8_t CRTC_CURSOR_LOW = 0x0F;

// BIOS data area, page 0 cursor position
constexpr std::uintptr_t BDA_CURSOR_COL = qos::low_memory(0x450);
constexpr std::uintptr_t BDA_CURSOR_ROW = qos::low_memory(0x451);

volatile std::uint16_t &vga_cell(const std::uint32_t index)
{
	return qos::memory_loc<std::uint16_t>(VGA_TEXT_BASE + index * 2);
}

std::uint16_t vga_entry(const char c)
{
	return static_cast<std::uint16_t>(vga_attr << 8 | static_cast<std::uint8_t>(c));
}

} // namespace qos::vga::detail

using namespace qos::vga::detail;

std::uint32_t vga_cursor = 0;
std::uint8_t vga_attr = 0x07;	// light grey on black

QOS_C_CALL void vga_init()
{
	vga_cursor = qos::peek(BDA_CURSOR_ROW) * VGA_COLS + qos::peek(BDA_CURSOR_COL);
}

// Set by vga_set_sink (constant-initialised: none)
VgaSink vga_sink = nullptr;

QOS_CALL void vga_set_sink(const VgaSink sink)
{
	vga_sink = sink;
}

QOS_C_CALL void vga_putchar(const char c)
{
	qos::uart::put(c);	// a copy on the serial port (nothing until uart::init() found one)
	if (const auto sink = vga_sink; sink != nullptr) {
		sink(std::string_view{&c, 1});
		return;
	}
	auto cursor = vga_cursor;

	switch (c) {
	case '\n':
		cursor += VGA_COLS;
		[[fallthrough]];
	case '\r':
		cursor -= cursor % VGA_COLS;
		break;
	case '\b':	// one cell back on the line, cleared
		if (cursor % VGA_COLS != 0) {
			--cursor;
			vga_cell(cursor) = vga_entry(' ');
		}
		break;
	default:
		vga_cell(cursor) = vga_entry(c);
		++cursor;
		break;
	}

	if (cursor >= VGA_COLS * VGA_ROWS) {
		vga_scroll();
		cursor -= VGA_COLS;
	}

	vga_cursor = cursor;
	vga_set_hwcursor();
}

QOS_C_CALL void vga_print(const char *str)
{
	for (; *str != '\0'; ++str) {
		vga_putchar(*str);
	}
}

QOS_C_CALL void vga_println(const char *str)
{
	vga_print(str);
	vga_putchar('\n');
}

QOS_CALL void vga_print(const std::string_view str)
{
	if (const auto sink = vga_sink; sink != nullptr) {
		for (const char c : str) {
			qos::uart::put(c);
		}
		sink(str);	// in one piece
		return;
	}
	for (const char c : str) {
		vga_putchar(c);
	}
}

QOS_CALL void vga_println(const std::string_view str)
{
	vga_print(str);
	vga_putchar('\n');
}

QOS_C_CALL void vga_printhex(const std::uint32_t value, std::uint32_t digits)
{
	while (digits-- > 0) {
		const auto nibble = static_cast<char>((value >> (digits * 4)) & 0xF);
		vga_putchar(nibble < 10 ? '0' + nibble : 'A' + nibble - 10);
	}
}

QOS_C_CALL void vga_scroll()
{
	for (std::uint32_t i = 0; i < VGA_COLS * (VGA_ROWS - 1); ++i) {
		vga_cell(i) = vga_cell(i + VGA_COLS);
	}
	for (std::uint32_t i = VGA_COLS * (VGA_ROWS - 1); i < VGA_COLS * VGA_ROWS; ++i) {
		vga_cell(i) = vga_entry(' ');
	}
}

QOS_C_CALL void vga_set_hwcursor()
{
	const auto cursor = vga_cursor;
	qos::outb(VGA_CRTC_INDEX, CRTC_CURSOR_LOW);
	qos::outb(VGA_CRTC_DATA, static_cast<std::uint8_t>(cursor));
	qos::outb(VGA_CRTC_INDEX, CRTC_CURSOR_HIGH);
	qos::outb(VGA_CRTC_DATA, static_cast<std::uint8_t>(cursor >> 8));
}
