// The screen shared by several processors (see qos/kernel/screen.h)
#include "qos/kernel/screen.h"
#include "qos/kernel/cpu.h"
#include "qos/kernel/serial_port.h"
#include "qos/kernel/symbols.h"
#include "qos/modules/channels.h"
#include "qos/spinlock.h"
#include "qos/vga.h"

#include <cstdint>
#include <string_view>

using namespace std::literals;

// Internal to this file
namespace qos::screen::detail {

constexpr std::uint32_t NO_OWNER = 0xFFFFFFFF;
constexpr std::uint32_t APIC_ID_SHIFT = 24;		// LAPIC_ID: the ID in bits 24-31
constexpr std::uint32_t HALT_LINE_TRIES = 10000000;	// with pause: well under a second

SpinLock lock;
// The number of the processor that holds the lock. Only the holder writes
// it, so a processor that reads its own here holds the lock.
volatile std::uint32_t owner = NO_OWNER;
std::uint32_t depth;	// Lines the holder has open; only the holder touches it

std::uint32_t this_processor()
{
	return cpu::here().number;	// 0 before the others are known: only the BSP runs then
}

// The module channels' exports QKernel uses (qos/modules/channels.h); found
// once, by attach_terminals
using ConsoleWrite = decltype(channels::console_write);
using Show = decltype(channels::show);
using Scroll = decltype(channels::scroll);
using Shown = decltype(channels::shown);

ConsoleWrite *console_write;	// the sink once set
Show *show;
Scroll *scroll;
Shown *shown;

// The sink: QKernel's output to terminal 0 (vga_set_sink wants a plain
// function, not the export's pointer)
void to_terminal(const std::string_view text)
{
	console_write(text);
}

bool is_held_by(const std::uint32_t self)
{
	return owner == self;
}

void become_owner(const std::uint32_t self)
{
	owner = self;
	depth = 1;
}

// Whether that was the outermost Line: the screen is released
bool leave()
{
	if (--depth != 0) {
		return false;
	}
	owner = NO_OWNER;
	lock.unlock();
	return true;
}

// A Line begins and ends
void begin()
{
	const auto self = this_processor();
	if (is_held_by(self)) {
		++depth;
		return;
	}
	lock.lock();
	become_owner(self);
}

void end()
{
	if (depth == 1) {
		serial_port::end_line();	// still ours: the line moves into the serial buffer whole
	}
	if (leave()) {
		serial_port::send_buffered();	// the serial copy, now that the screen is free
	}
}

// Whether what faulted ran in ring 3
bool is_program(const idt::Frame &frame)
{
	constexpr std::uint32_t RING_MASK = 3;
	return (frame.cs & RING_MASK) == RING_MASK;
}

} // namespace qos::screen::detail

using namespace qos::screen::detail;

namespace qos::screen {

Line::Line() { begin(); }

Line::~Line() { end(); }

QOS_CALL bool take_for_exception(const idt::Frame &frame)
{
	if (!is_program(frame)) {
		return take_for_halt_line();
	}
	begin();
	return true;
}

QOS_CALL void release_after_exception(const idt::Frame &frame, const bool taken)
{
	if (!is_program(frame)) {
		release_after_halt_line(taken);
		return;
	}
	end();
}

QOS_CALL bool take_for_halt_line()
{
	vga_set_sink(nullptr);	// the halt line straight to the screen, from now on
	if (const auto leave_picture = symbols::find_export<channels::leave_picture>()) {
		leave_picture();	// the text screen, if the terminals were in a picture
	}
	const auto self = this_processor();
	if (is_held_by(self)) {
		++depth;	// it faulted while printing: the line goes on after what is there
		return true;
	}
	for (std::uint32_t i = 0; i < HALT_LINE_TRIES; ++i) {
		if (lock.try_lock()) {
			become_owner(self);
			return true;
		}
		asm volatile("pause");
	}
	return false;
}

QOS_CALL void release_after_halt_line(const bool taken)
{
	if (taken) {	// all of it, also Lines open from before: this processor halts for good
		serial_port::end_line();
		depth = 0;
		owner = NO_OWNER;
		lock.unlock();
	}
	serial_port::send_buffered_before_halt();
}

QOS_CALL bool is_held_here()
{
	return is_held_by(this_processor());
}

QOS_CALL void attach_terminals()
{
	auto *take_screen = symbols::find_export<channels::take_screen>();
	auto *write = symbols::find_export<channels::console_write>();
	if (take_screen == nullptr || write == nullptr) {
		return;	// no channels: the screen stays QKernel's
	}
	const Line line;	// no other processor prints meanwhile
	take_screen(vga_cursor);
	console_write = write;
	show = symbols::find_export<channels::show>();
	scroll = symbols::find_export<channels::scroll>();
	shown = symbols::find_export<channels::shown>();
	vga_set_sink(to_terminal);
}

QOS_CALL void switch_terminal(const std::uint32_t terminal)
{
	if (show != nullptr) {
		static_cast<void>(show(static_cast<channels::Terminal>(terminal)));	// false: no screen yet
	}
}

QOS_CALL std::uint32_t shown_terminal()
{
	return shown != nullptr ? static_cast<std::uint32_t>(shown()) : 0;
}

QOS_CALL void scroll_terminal(const std::int32_t lines)
{
	if (scroll != nullptr) {
		scroll(lines);
	}
}

} // namespace qos::screen
