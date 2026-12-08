#pragma once
// COM1's 16550 UART (uart.cpp): set to 115200 baud 8N1 without
// interrupts, written to by polling. QKernel sends to COM1 too (its screen
// copy, qos/uart.h): both hold its lock (Environment::serial_port_lock).
#include "qos/spinlock.h"

#include <cstdint>
#include <span>

namespace serial::uart {

// Sets the UART up, if there is one; lock: QKernel's, nullptr for none
void start(qos::SpinLock *lock);
bool is_usable();	// false: none, or it stopped taking bytes
// Bytes sent ("\n" as "\r\n"); fewer if the UART stays busy
std::uint32_t write(std::span<const char> data);

} // namespace serial::uart
