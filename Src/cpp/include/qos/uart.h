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

#include <cstdint>

namespace qos::uart {

// Whether COM1 is there; false until init()
QOS_CALL bool init();

// The copy of the screen output (vga_putchar): to the sink if one is set,
// otherwise send(c)
QOS_CALL void put(char c);

// Send one character to the port now ('\n' as "\r\n"); nothing without a UART
QOS_CALL void send(char c);

// QKernel: sending without waiting (qos/kernel/serial_port.h)
constexpr std::uint32_t FIFO_SIZE = 16;
QOS_CALL bool is_usable();
QOS_CALL bool has_room();		// for FIFO_SIZE characters ('\n' counts as two)
QOS_CALL void send_unchecked(char c);	// as send(), without waiting: only after has_room()

// QKernel: put() hands each character to sink instead of sending it, so
// the screen copy is buffered and sent under the serial port's own lock
// (qos/kernel/serial_port.h); stage 2 sets none
using Sink = void (QOS_CALL *)(char c);
QOS_CALL void set_sink(Sink sink);

} // namespace qos::uart
