#pragma once

// The interface of the ring 0 module serial (Src/modules/serial/): text out
// through the first serial port (COM1, a 16550 UART at port 0x3F8), for
// logs and output longer than a screen. Plain C++: it needs nothing from
// QOS. Open to programs and modules.
//
// The module sets the port up in its init(): 115200 baud, 8 data bits, no
// parity, 1 stop bit, FIFOs on, its interrupts off (it polls). Without a
// UART there (its scratch register doesn't read back), it still loads, and
// write() takes nothing. In QEMU: ./run.sh --serial FILE writes COM1 to
// FILE.

#include <cstdint>
#include <span>

namespace serial {

// serial::usable() -> whether COM1 is there and still takes bytes (a UART
// that stops taking them is given up on)
[[nodiscard]] bool usable();

// serial::write(data) -> how many bytes of data were sent: all of them, 0
// without a UART (or when it stops taking bytes). Each '\n' goes out as
// "\r\n", as terminals expect.
std::uint32_t write(std::span<const char> data);

} // namespace serial
