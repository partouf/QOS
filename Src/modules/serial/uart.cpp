// COM1's 16550 UART (uart.h)
#include "uart.h"

#include "qos/abi/hardware.h"
#include "qos/io.h"
#include "qos/spinlock.h"

#include <cstdint>
#include <span>

namespace serial::uart::detail {

constexpr std::uint16_t PORT = 0x3F8;	// COM1
QOS_HARDWARE(DRIVEN) = {qos::hardware::not_listed("COM1")};

// 16550 registers (offsets from PORT)
constexpr std::uint16_t DATA = 0;	// transmit / receive; with DLAB: divisor low byte
constexpr std::uint16_t LSR = 5;	// line status
constexpr std::uint16_t SCRATCH = 7;

constexpr std::uint8_t LSR_THR_EMPTY = 0x20;	// room for the next byte
constexpr std::uint32_t WAIT_LIMIT = 100000;	// polls before giving up on a byte

bool usable;
qos::SpinLock own_lock;			// for a QKernel that gives none
qos::SpinLock *port_lock = &own_lock;	// QKernel's (Environment::serial_port_lock): it sends to COM1 too

// One byte out; false if the UART stays busy
bool put(const char c)
{
	for (std::uint32_t i = 0; i < WAIT_LIMIT; ++i) {
		if ((qos::inb(PORT + LSR) & LSR_THR_EMPTY) != 0) {
			qos::outb(PORT + DATA, static_cast<std::uint8_t>(c));
			return true;
		}
	}
	usable = false;	// it stopped taking bytes: don't wait on it again
	return false;
}

} // namespace serial::uart::detail

namespace serial::uart {

void start(qos::SpinLock *lock)
{
	if (lock != nullptr) {
		detail::port_lock = lock;
	}
	const qos::SpinLock::Hold held{*detail::port_lock};
	// A UART keeps what is written to its scratch register
	qos::outb(detail::PORT + detail::SCRATCH, 0xA5);
	detail::usable = qos::inb(detail::PORT + detail::SCRATCH) == 0xA5;
	if (!detail::usable) {
		return;	// write() takes nothing
	}
	// QKernel set the rest up and sends its log through it
	// (qos/kernel/serial_port.h): nothing of that may change
}

bool is_usable()
{
	return detail::usable;
}

std::uint32_t write(const std::span<const char> data)
{
	if (!detail::usable) {
		return 0;
	}
	const qos::SpinLock::Hold held{*detail::port_lock};
	std::uint32_t sent = 0;
	for (const char c : data) {
		if ((c == '\n' && !detail::put('\r')) || !detail::put(c)) {
			break;
		}
		++sent;
	}
	return sent;
}

} // namespace serial::uart
