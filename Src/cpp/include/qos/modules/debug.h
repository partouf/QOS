#pragma once

// The interface of QKernel's module debug (Src/cpp/kernel/modules/debug_module.cpp):
// output for testing modules, as DEBUG_PRINT is for programs. Plain C++:
// it needs nothing from QOS. For modules only; QKernel registers it before
// it loads any module, and a module links against Output/libdebug.so.
// How modules really report anything is still to be designed.

#include <cstdint>
#include <span>
#include <string_view>

namespace debug {

// debug::print(text): text on the screen, as it is (no newline added)
void print(std::string_view text);

// debug::log(text): text to COM1 only (serial.log in QEMU), not the screen,
// as it is; a line in one piece, not mixed with other processors' output.
// Doesn't wait for the port: it goes out from memory.
// For logs too long or too frequent for the screen.
void log(std::string_view text);

// The last 64KB of everything that goes to COM1 (the screen's text and
// log()), kept in memory, also without a serial port. For daemons and up
// (clearances 0-2), so from sbin/probed:
//   local at = qos.call("_ZN5debug7log_endEv")
//   print(select(2, qos.call("_ZN5debug8read_logEjSt4spanIcLj4294967295EE", at - 4000, qos.out(4000))))
//
// debug::log_end() -> how many characters went into it since QKernel
// started; debug::read_log(position, into) -> how many of them, from the
// one at position on, were copied into into (0: overwritten since)
std::uint32_t log_end();
std::uint32_t read_log(std::uint32_t position, std::span<char> into);

} // namespace debug
