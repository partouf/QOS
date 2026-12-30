// Hardware interrupts (see qos/kernel/irq.h)
#include "qos/kernel/irq.h"
#include "qos/kernel/apic.h"
#include "qos/kernel/cpu.h"
#include "qos/kernel/device_interrupts.h"
#include "qos/kernel/keyboard.h"
#include "qos/idt.h"
#include "qos/kernel/pic.h"
#include "qos/kernel/program_alarm.h"
#include "qos/kernel/screen.h"
#include "qos/kernel/usermode.h"
#include "qos/vga.h"

#include <cstdint>
#include <string_view>

extern "C" char IRQ_STUBS[];		// irq.inc: one stub per vector from FIRST_VECTOR
extern "C" char IRQ_STUB_SPURIOUS[];	// irq.inc: apic::SPURIOUS_VECTOR

namespace qos::irq::detail {

constexpr std::uint32_t IRQ_STUB_SIZE = 12;	// must match irq.inc
constexpr std::uint8_t FIRST_VECTOR = 0x20;	// IRQ_STUBS[0]
constexpr std::uint8_t STUB_COUNT = 88;		// 0x20-0x77, must match irq.inc
constexpr std::uint8_t ATTR_ERROR = 0x4F;	// white on red, as an exception

// An interrupt nobody expects: say which, and stop
[[noreturn]] void halt_unexpected(const std::uint32_t vector)
{
	using namespace std::literals;
	const bool screen_taken = screen::take_for_halt_line();
	vga_attr = ATTR_ERROR;
	if (vga_cursor % 80 != 0) {
		vga_putchar('\n');
	}
	vga_print("UNEXPECTED IRQ, vector 0x"sv);
	vga_printhex(vector, 2);
	vga_putchar('\n');
	screen::release_after_halt_line(screen_taken);
	for (;;) {
		asm volatile("cli; hlt");
	}
}

} // namespace qos::irq::detail

using namespace qos::irq::detail;

namespace qos::irq {

QOS_CALL void init()
{
	for (std::uint32_t i = 0; i < STUB_COUNT; ++i) {
		idt::set_gate(static_cast<std::uint8_t>(FIRST_VECTOR + i), IRQ_STUBS + i * IRQ_STUB_SIZE, 0);
	}
	idt::set_gate(apic::SPURIOUS_VECTOR, IRQ_STUB_SPURIOUS, 0);
}

} // namespace qos::irq

QOS_C_CALL void irq_handler(const std::uint32_t vector, qos::irq::Interrupted *const interrupted)
{
	if (vector >= qos::pic::MASTER_VECTOR && vector < qos::pic::MASTER_VECTOR + qos::pic::VECTORS) {
		const auto irq = static_cast<std::uint8_t>(vector - qos::pic::MASTER_VECTOR);
		if (qos::pic::is_spurious(irq)) {
			qos::pic::ignore_spurious(irq);	// a masked 8259 may still do this
			return;
		}
	}
	switch (vector) {
	case qos::apic::SPURIOUS_VECTOR:
		qos::apic::handle_spurious();
		return;
	case qos::apic::ERROR_VECTOR:
		qos::apic::handle_error();
		return;
	case qos::apic::SELF_TEST_VECTOR:
		qos::apic::handle_self_test();
		return;
	case qos::apic::TIMER_VECTOR:
		qos::apic::handle_timer();
		return;
	case qos::apic::CALL_VECTOR:
		qos::cpu::handle_call();
		return;
	case qos::apic::WAKE_VECTOR:	// only wakes the processor from hlt: it looks itself what changed
		qos::apic::eoi();
		return;
	case qos::apic::END_VECTOR:	// ring 3 of a program asked to end: ended here (doesn't return then)
		qos::apic::eoi();
		qos::usermode::end_if_asked(interrupted->cs);
		return;
	case qos::apic::ALARM_VECTOR:	// a time a program asked for: ring 3 may go on in its entry
		qos::apic::eoi();
		qos::program_alarm::handle_interrupt(*interrupted);
		return;
	case qos::apic::IO_APIC_FIRST_VECTOR + qos::keyboard::IRQ:
		qos::keyboard::handle_interrupt();
		qos::apic::eoi();
		return;
	default:
		if (qos::device_interrupts::is_device_vector(vector)) {
			qos::device_interrupts::handle(static_cast<std::uint8_t>(vector));
			return;
		}
		halt_unexpected(vector);
	}
}
