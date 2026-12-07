#pragma once

// The interface of QKernel's module debug (Src/cpp/kernel/debug_module.cpp):
// output for testing modules, as DEBUG_PRINT is for programs. Plain C++:
// it needs nothing from QOS. For modules only; QKernel registers it before
// it loads any module, and a module links against Output/libdebug.so.
// How modules really report anything is still to be designed.

#include <string_view>

namespace debug {

// debug::print(text): text on the screen, as it is (no newline added)
void print(std::string_view text);

// debug::log(text): text to COM1 only (serial.log in QEMU), not the screen,
// as it is; a line in one piece, not mixed with other processors' output.
// For logs too long or too frequent for the screen.
void log(std::string_view text);

} // namespace debug
