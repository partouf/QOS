#pragma once

// VGA text output (80x25, colour) for protected mode, written directly to
// video memory at 0xB8000. Implemented in Src/cpp/vga.cpp; NASM code calls
// the wrappers in Src/include/vga.inc (VGA_INIT, VGA_PUTCHAR, ...), which
// keep every register intact.
//
// Requires a flat DS (base 0).

#include "qos/qos.h"

#include <cstdint>
#include <string_view>

// Defined in vga.inc (shared with NASM code such as the exception handler)
extern "C" std::uint32_t VGA_CURSOR;	// current cell, row * 80 + column
extern "C" std::uint8_t VGA_ATTR;	// colour attribute for new characters

// Continue output where the BIOS left its cursor
QOS_C_CALL void vga_init();

// Write one character at the cursor and advance it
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

// Move the blinking hardware cursor to VGA_CURSOR
QOS_C_CALL void vga_set_hwcursor();
