// COM1 shared by several processors (see qos/kernel/serial_port.h)
#include "qos/kernel/serial_port.h"
#include "qos/kernel/screen.h"
#include "qos/uart.h"

#include <cstdint>
#include <span>

// Internal to this file
namespace qos::serial_port::detail {

constexpr std::uint32_t BUFFER_SIZE = 4096;	// a power of two: positions wrap with a mask
constexpr std::uint32_t LINE_SIZE = 512;		// a Line longer than this goes out in parts
constexpr std::uint32_t CHUNK = 64;		// taken out of the buffer at a time, then sent
constexpr std::uint32_t HALT_TRIES = 10000000;	// with pause: well under a second

SpinLock port_lock;	// everything sent to COM1
SpinLock buffer_lock;	// the buffer below; only held briefly, never while sending
char characters[BUFFER_SIZE];
std::uint32_t read_position;	// both only grow; the difference is what is buffered
std::uint32_t write_position;
// The output of the Line being printed; only the processor that holds the
// screen touches it, and moves it into the buffer before releasing it
char line[LINE_SIZE];
std::uint32_t line_length;

bool is_full()
{
	return write_position - read_position == BUFFER_SIZE;
}

// Up to CHUNK characters out of the buffer; how many
std::uint32_t take(char (&chunk)[CHUNK])
{
	const SpinLock::Hold hold{buffer_lock};
	std::uint32_t count = 0;
	while (count < CHUNK && read_position != write_position) {
		chunk[count++] = characters[read_position++ % BUFFER_SIZE];
	}
	return count;
}

// Into the buffer in one piece, unless it doesn't fit (then sent in parts)
void append(std::span<const char> text)
{
	while (!text.empty()) {
		{
			const SpinLock::Hold hold{buffer_lock};
			while (!text.empty() && !is_full()) {
				characters[write_position++ % BUFFER_SIZE] = text.front();
				text = text.subspan(1);
			}
		}
		if (!text.empty()) {
			qos::serial_port::send_buffered();	// full: make room (rare)
		}
	}
}

// Send everything buffered; the caller has port_lock (or gave up on it)
void send_all()
{
	char chunk[CHUNK];
	for (auto count = take(chunk); count != 0; count = take(chunk)) {
		for (std::uint32_t i = 0; i < count; ++i) {
			uart::send(chunk[i]);
		}
	}
}

} // namespace qos::serial_port::detail

using namespace qos::serial_port::detail;

namespace qos::serial_port {

QOS_CALL void init()
{
	uart::set_sink(buffer);
}

QOS_CALL SpinLock &lock()
{
	return port_lock;
}

QOS_CALL void buffer(const char c)
{
	if (screen::is_held_here()) {
		if (line_length == LINE_SIZE) {
			end_line();
		}
		line[line_length++] = c;
		return;
	}
	append(std::span<const char>{&c, 1});
	send_buffered();
}

QOS_CALL void end_line()
{
	append(std::span<const char>{line, line_length});
	line_length = 0;
}

QOS_CALL void send_buffered()
{
	const SpinLock::Hold hold{port_lock};
	send_all();
}

QOS_CALL void write(const std::string_view text)
{
	append(std::span<const char>{text.data(), text.size()});
	send_buffered();
}

QOS_CALL void send_buffered_before_halt()
{
	const interrupts::Off off;
	for (std::uint32_t i = 0; i < HALT_TRIES; ++i) {
		if (port_lock.try_lock()) {
			send_all();
			port_lock.unlock();
			return;
		}
		asm volatile("pause");
	}
	send_all();
}

} // namespace qos::serial_port
