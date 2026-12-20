#pragma once

// COM1 shared by several processors and by the module serial (QKernel,
// Src/cpp/kernel/devices/serial_port.cpp; Docs/SMP.md, milestone 3). One lock,
// lock(), for everything sent to the port: QKernel's copy of the screen
// output and mods/serial, which gets it through
// module_api::Environment::serial_port_lock.
//
// The screen copy and the modules' log (debug::log) go into one log in
// memory, in order, whose last 64KB can be read (read_log, also without a
// UART), and from there to the port. Once the boot processor only serves
// (send_from_loop), it sends from there between its other work (send_some)
// and nobody waits for the port; without interrupts, as each would bring at
// most 16 characters. A port that falls more than the log behind skips
// ahead, with a note of how much. Before that, and when a processor halts
// on an error, whoever prints sends it all, waiting (about 7 ms for a
// line at 115200 baud). Inside a screen::Line the characters are collected
// and moved into the log as a whole when the outermost Line ends.

#include "qos/qos.h"
#include "qos/spinlock.h"

#include <cstdint>
#include <span>
#include <string_view>

namespace qos::serial_port {

// Hand the screen copy to buffer() from now on (uart::set_sink)
QOS_CALL void init();

// From now on the boot processor's loop sends (forwarded_calls::
// serve_forever), if there is a UART
QOS_CALL void send_from_loop();

// As much as the UART takes now, without waiting: whether there is more. On
// the boot processor, from that loop.
QOS_CALL bool send_some();

// Held by whoever sends to COM1
QOS_CALL SpinLock &lock();

// The screen copy's sink. Outside a screen::Line the character goes into
// the buffer and out at once; inside one, into the Line's own buffer.
QOS_CALL void buffer(char c);

// The Line ends (screen::Line, while its processor still holds the
// screen): its output moves into the buffer as one piece, so that output
// from elsewhere can't land in the middle of it on the port
QOS_CALL void end_line();

// Send what is there, under lock(), waiting for it; nothing to do once the
// boot processor's loop sends
QOS_CALL void send_buffered();

// text to COM1 only, not the screen (module debug's log): into the log in
// one piece, as a Line's output
QOS_CALL void write(std::string_view text);

// The same for a processor about to halt: waits only a short while for
// lock(), then sends anyway (another processor may be stuck holding it)
QOS_CALL void send_buffered_before_halt();

// The log in memory: how many characters were written since QKernel
// started, and those from position on into into: how many (0 if they are
// overwritten already: only the last 64KB are kept)
QOS_CALL std::uint32_t log_end();
QOS_CALL std::uint32_t read_log(std::uint32_t position, std::span<char> into);

} // namespace qos::serial_port
