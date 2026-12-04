#pragma once

// COM1 (a 16550 UART at port 0x3F8) for stage 2 and QKernel
// (Src/cpp/common/uart.cpp): vga_putchar sends every character it puts on
// the screen here too, so the serial port carries a copy of all screen
// output (in QEMU, ./run.sh writes it to serial.log). Each program has its
// own copy of this code and state.
//
// init() checks that the UART is there (its scratch register reads back)
// and sets it up: 115200 baud, 8N1, FIFOs on, its interrupts off (polling).
// It first waits until anything still being sent has gone, so calling it
// again (QKernel after stage 2, the module serial) loses nothing. Without a
// UART, put() does nothing.

#include "qos/qos.h"

namespace qos::uart {

// Whether COM1 is there; false until init()
QOS_CALL bool init();

// Send one character ('\n' as "\r\n"); nothing without a UART
QOS_CALL void put(char c);

} // namespace qos::uart
