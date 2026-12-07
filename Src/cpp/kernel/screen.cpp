// The screen shared by several processors (see qos/kernel/screen.h)
#include "qos/kernel/screen.h"
#include "qos/kernel/apic.h"
#include "qos/kernel/serial_port.h"
#include "qos/kernel/symbols.h"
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
// The APIC ID of the processor that holds the lock. Only the holder writes
// it, so a processor that reads its own ID here holds the lock.
volatile std::uint32_t owner = NO_OWNER;
std::uint32_t depth;	// Lines the holder has open; only the holder touches it

std::uint32_t this_processor()
{
	return apic::lapic_read(apic::LAPIC_ID) >> APIC_ID_SHIFT;	// 0 before the APIC is mapped: only the BSP runs then
}

// The module channels' exports QKernel uses (qos/modules/channels.h); found
// once, by attach_terminals
using TakeScreen = void(std::uint32_t cursor);
using ConsoleWrite = void(std::string_view text);
using Show = bool(std::uint32_t terminal);
using Scroll = void(std::int32_t lines);
using Shown = std::uint32_t();

ConsoleWrite *console_write;	// the sink once set
Show *show;
Scroll *scroll;
Shown *shown;

template <typename Function>
Function *find(const std::string_view mangled)
{
	return reinterpret_cast<Function *>(symbols::function(symbols::lookup(mangled)));
}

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

} // namespace qos::screen::detail

using namespace qos::screen::detail;

namespace qos::screen {

Line::Line()
{
	const auto self = this_processor();
	if (is_held_by(self)) {
		++depth;
		return;
	}
	lock.lock();
	become_owner(self);
}

Line::~Line()
{
	if (depth == 1) {
		serial_port::end_line();	// still ours: the line moves into the serial buffer whole
	}
	if (leave()) {
		serial_port::send_buffered();	// the serial copy, now that the screen is free
	}
}

QOS_CALL bool take_for_halt_line()
{
	vga_set_sink(nullptr);	// the halt line straight to the screen, from now on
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
	auto *take_screen = find<TakeScreen>("_ZN8channels11take_screenEj"sv);
	auto *write = find<ConsoleWrite>("_ZN8channels13console_writeESt17basic_string_viewIcSt11char_traitsIcEE"sv);
	if (take_screen == nullptr || write == nullptr) {
		return;	// no channels: the screen stays QKernel's
	}
	const Line line;	// no other processor prints meanwhile
	take_screen(vga_cursor);
	console_write = write;
	show = find<Show>("_ZN8channels4showEj"sv);
	scroll = find<Scroll>("_ZN8channels6scrollEi"sv);
	shown = find<Shown>("_ZN8channels5shownEv"sv);
	vga_set_sink(to_terminal);
}

QOS_CALL void switch_terminal(const std::uint32_t terminal)
{
	if (show != nullptr) {
		show(terminal);
	}
}

QOS_CALL std::uint32_t shown_terminal()
{
	return shown != nullptr ? shown() : 0;
}

QOS_CALL void scroll_terminal(const std::int32_t lines)
{
	if (scroll != nullptr) {
		scroll(lines);
	}
}

} // namespace qos::screen
