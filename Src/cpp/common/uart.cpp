// COM1 for stage 2 and QKernel (see qos/uart.h)
#include "qos/uart.h"
#include "qos/io.h"

#include <cstdint>

// Internal to this file
namespace qos::uart::detail {

constexpr std::uint16_t PORT = 0x3F8;	// COM1

// 16550 registers (offsets from PORT)
constexpr std::uint16_t DATA = 0;	// transmit; with DLAB: divisor low byte
constexpr std::uint16_t IER = 1;	// interrupt enable; with DLAB: divisor high byte
constexpr std::uint16_t FCR = 2;	// FIFO control
constexpr std::uint16_t LCR = 3;	// line control
constexpr std::uint16_t MCR = 4;	// modem control
constexpr std::uint16_t LSR = 5;	// line status
constexpr std::uint16_t SCRATCH = 7;

constexpr std::uint8_t LCR_8N1 = 0x03;
constexpr std::uint8_t LCR_DLAB = 0x80;		// divisor latch access
constexpr std::uint8_t FCR_ENABLE_CLEAR = 0xC7;	// FIFOs on and cleared, 14-byte trigger
constexpr std::uint8_t MCR_DTR_RTS = 0x03;	// not OUT2: no interrupts reach the PIC
constexpr std::uint8_t LSR_THR_EMPTY = 0x20;	// room for the next byte
constexpr std::uint8_t LSR_IDLE = 0x40;		// everything sent
constexpr std::uint16_t DIVISOR = 1;		// 115200 baud
constexpr std::uint32_t WAIT_LIMIT = 100000;	// polls before giving up

bool usable;	// .bss: false until init() finds the UART
Sink sink;

// Wait until the line status has bit set; false if it never comes
bool wait_for(const std::uint8_t bit)
{
	for (std::uint32_t i = 0; i < WAIT_LIMIT; ++i) {
		if ((inb(PORT + LSR) & bit) != 0) {
			return true;
		}
	}
	return false;
}

void send_byte(const char c)
{
	if (!wait_for(LSR_THR_EMPTY)) {
		usable = false;	// it stopped taking bytes: don't wait on it again
		return;
	}
	outb(PORT + DATA, static_cast<std::uint8_t>(c));
}

} // namespace qos::uart::detail

using namespace qos::uart::detail;

namespace qos::uart {

QOS_CALL bool init()
{
	outb(PORT + SCRATCH, 0xA5);
	usable = inb(PORT + SCRATCH) == 0xA5;
	if (!usable) {
		return false;
	}
	wait_for(LSR_IDLE);	// what an earlier init's owner sent goes out first
	outb(PORT + IER, 0);
	outb(PORT + LCR, LCR_DLAB);
	outb(PORT + DATA, DIVISOR & 0xFF);
	outb(PORT + IER, DIVISOR >> 8);
	outb(PORT + LCR, LCR_8N1);
	outb(PORT + FCR, FCR_ENABLE_CLEAR);
	outb(PORT + MCR, MCR_DTR_RTS);
	return true;
}

QOS_CALL void put(const char c)
{
	if (sink != nullptr) {
		sink(c);
	} else {
		send(c);
	}
}

QOS_CALL void send(const char c)
{
	if (!usable) {
		return;
	}
	if (c == '\n') {
		send_byte('\r');
	}
	send_byte(c);
}

QOS_CALL bool is_usable()
{
	return usable;
}

QOS_CALL bool has_room()
{
	return (inb(PORT + LSR) & LSR_THR_EMPTY) != 0;
}

QOS_CALL void send_unchecked(const char c)
{
	if (c == '\n') {
		outb(PORT + DATA, '\r');
	}
	outb(PORT + DATA, static_cast<std::uint8_t>(c));
}

QOS_CALL void set_sink(const Sink new_sink)
{
	sink = new_sink;
}

} // namespace qos::uart
