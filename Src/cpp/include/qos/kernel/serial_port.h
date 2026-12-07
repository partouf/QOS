#pragma once

// COM1 shared by several processors and by the module serial (QKernel,
// Src/cpp/kernel/serial_port.cpp; Docs/SMP.md, milestone 3). One lock,
// lock(), for everything sent to the port: QKernel's copy of the screen
// output and mods/serial, which gets it through
// module_api::Environment::serial_port_lock.
//
// The screen copy goes through a buffer, so that the screen isn't held
// while the UART sends (about 7 ms for a line at 115200 baud): inside a
// screen::Line its characters are collected, moved into the buffer as a
// whole when the outermost Line ends and sent after the screen is
// released; outside a Line they go out at once.

#include "qos/qos.h"
#include "qos/spinlock.h"

#include <string_view>

namespace qos::serial_port {

// Hand the screen copy to buffer() from now on (uart::set_sink)
QOS_CALL void init();

// Held by whoever sends to COM1
QOS_CALL SpinLock &lock();

// The screen copy's sink. Outside a screen::Line the character goes into
// the buffer and out at once; inside one, into the Line's own buffer.
QOS_CALL void buffer(char c);

// The Line ends (screen::Line, while its processor still holds the
// screen): its output moves into the buffer as one piece, so that output
// from elsewhere can't land in the middle of it on the port
QOS_CALL void end_line();

// Send what is buffered, under lock()
QOS_CALL void send_buffered();

// text to COM1 only, not the screen (module debug's log): into the buffer
// in one piece (as a Line's output), then sent
QOS_CALL void write(std::string_view text);

// The same for a processor about to halt: waits only a short while for
// lock(), then sends anyway (another processor may be stuck holding it)
QOS_CALL void send_buffered_before_halt();

} // namespace qos::serial_port
