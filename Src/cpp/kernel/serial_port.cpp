// COM1 shared by several processors, and the log in memory (see
// qos/kernel/serial_port.h)
#include "qos/kernel/serial_port.h"
#include "qos/kernel/screen.h"
#include "qos/text_line.h"
#include "qos/uart.h"

#include <cstdint>
#include <span>

// Internal to this file
namespace qos::serial_port::detail {

constexpr std::uint32_t LOG_SIZE = 65536;	// a power of two: positions wrap with a mask
constexpr std::uint32_t LINE_SIZE = 512;		// a Line longer than this goes out in parts
constexpr std::uint32_t HALT_TRIES = 10000000;	// with pause: well under a second

// How the log gets to the port
enum class Sending : std::uint8_t {
	BY_WAITING,	// whoever adds to it sends it: until send_from_loop, and from a halt on
	FROM_LOOP,	// nobody waits: the boot processor sends it between its work (send_some)
};

SpinLock port_lock;	// everything sent to COM1
SpinLock log_lock;	// the log and what is below it; only held briefly, never while waiting for the port
char characters[LOG_SIZE];
std::uint32_t written;	// both count characters from the start of QKernel (and wrap); the last LOG_SIZE are there
std::uint32_t sent;
Sending sending = Sending::BY_WAITING;
// "[12345 characters not sent]", before the log goes on: the port was more
// than LOG_SIZE behind
TextLine skipped_note;
std::uint32_t skipped_note_sent;
// The output of the Line being printed; only the processor that holds the
// screen touches it, and moves it into the log before releasing it
char line[LINE_SIZE];
std::uint32_t line_length;

// The next characters for the port, at most into.size(): how many (log_lock held)
std::uint32_t take(const std::span<char> into)
{
	std::uint32_t count = 0;
	const auto note = skipped_note.view();
	while (count < into.size() && skipped_note_sent < note.size()) {
		into[count++] = note[skipped_note_sent++];
	}
	while (count < into.size() && sent != written) {
		into[count++] = characters[sent++ % LOG_SIZE];
	}
	return count;
}

// Everything, waiting for the port; the caller has port_lock (or gave up on it)
void send_all()
{
	char chunk[uart::FIFO_SIZE];
	for (;;) {
		std::uint32_t count;
		{
			const SpinLock::Hold hold{log_lock};
			count = take(chunk);
		}
		if (count == 0) {
			return;
		}
		for (std::uint32_t i = 0; i < count; ++i) {
			uart::send(chunk[i]);
		}
	}
}

bool has_unsent()
{
	const SpinLock::Hold hold{log_lock};
	return sent != written || skipped_note_sent < skipped_note.view().size();
}

// Into the log in one piece
void append(const std::span<const char> text)
{
	const SpinLock::Hold hold{log_lock};
	for (const char c : text) {
		characters[written++ % LOG_SIZE] = c;
	}
	const auto behind = written - sent;
	if (behind > LOG_SIZE) {	// overwritten before it was sent: on with the later half
		const auto skipped = behind - LOG_SIZE / 2;
		sent += skipped;
		skipped_note = TextLine{};
		skipped_note.add("\n[").add_number(skipped).add(" characters not sent]\n");
		skipped_note_sent = 0;
	}
}

} // namespace qos::serial_port::detail

using namespace qos::serial_port::detail;

namespace qos::serial_port {

QOS_CALL void init()
{
	uart::set_sink(buffer);
}

QOS_CALL void send_from_loop()
{
	if (uart::is_usable()) {
		sending = Sending::FROM_LOOP;
	}
}

QOS_CALL bool send_some()
{
	if (sending != Sending::FROM_LOOP || !port_lock.try_lock()) {
		return false;	// someone else uses the port: the next round
	}
	char chunk[uart::FIFO_SIZE / 2];	// a '\n' goes out as two: half the FIFO always fits
	std::uint32_t count = 0;
	bool is_more = true;
	if (!has_unsent()) {
		is_more = false;	// without asking the port: in a virtual machine that takes longer than a system call
	} else if (uart::has_room()) {
		const SpinLock::Hold hold{log_lock};
		count = take(chunk);
		is_more = sent != written;
	}
	// without the log's lock: whoever adds to it doesn't wait for the port
	for (std::uint32_t i = 0; i < count; ++i) {
		uart::send_unchecked(chunk[i]);
	}
	port_lock.unlock();
	return is_more;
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
	if (sending == Sending::FROM_LOOP) {
		return;	// the boot processor does
	}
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
	sending = Sending::BY_WAITING;	// for good: send_some does nothing any more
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

QOS_CALL std::uint32_t log_end()
{
	const SpinLock::Hold hold{log_lock};
	return written;
}

QOS_CALL std::uint32_t read_log(const std::uint32_t position, const std::span<char> into)
{
	const SpinLock::Hold hold{log_lock};
	const auto available = written - position;
	if (available > LOG_SIZE) {
		return 0;	// overwritten since, or not written yet
	}
	const auto count = available < into.size() ? available : static_cast<std::uint32_t>(into.size());
	for (std::uint32_t i = 0; i < count; ++i) {
		into[i] = characters[(position + i) % LOG_SIZE];
	}
	return count;
}

} // namespace qos::serial_port
