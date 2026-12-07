#pragma once

// VGA text output (80x25, colour) for protected mode, written directly to
// video memory at 0xB8000. Implemented in Src/cpp/common/vga.cpp.
//
// Requires a flat DS (base 0).

#include "qos/qos.h"

#include <cstdint>
#include <string_view>

extern std::uint32_t vga_cursor;	// current cell, row * 80 + column
extern std::uint8_t vga_attr;		// colour attribute for new characters

// Continue output where the BIOS left its cursor
QOS_C_CALL void vga_init();

// Write one character at the cursor and advance it; it also goes to the
// serial port (qos/uart.h) once uart::init() has found one
//   '\n' moves to the start of the next line
//   '\r' moves to the start of the current line
QOS_C_CALL void vga_putchar(char c);

// Write a null-terminated string
QOS_C_CALL void vga_print(const char *str);

// Write a null-terminated string followed by a newline
QOS_C_CALL void vga_println(const char *str);

// C++ only (string_view can't be passed from NASM)
QOS_CALL void vga_print(std::string_view str);
QOS_CALL void vga_println(std::string_view str);

// Write the lowest 'digits' (1..8) hex digits of value
QOS_C_CALL void vga_printhex(std::uint32_t value, std::uint32_t digits);

// Move every line up by one and clear the bottom line
QOS_C_CALL void vga_scroll();

// Move the blinking hardware cursor to vga_cursor
QOS_C_CALL void vga_set_hwcursor();

// Where the text goes instead of video memory (it still goes to the serial
// port first): QKernel hands the screen to the module channels' terminals
// (qos/kernel/screen.h, attach_terminals); nullptr (stage 2, and from a
// halt line on): video memory
using VgaSink = void (*)(std::string_view text);
QOS_CALL void vga_set_sink(VgaSink sink);
