// Hardware interrupts (see qos/kernel/irq.h)
#include "qos/kernel/irq.h"
#include "qos/idt.h"
#include "qos/kernel/pic.h"
#include "qos/vga.h"

#include <cstdint>
#include <string_view>

extern "C" char IRQ_STUBS[];	// irq.inc: one stub per vector from pic::MASTER_VECTOR

// Internal to this file
namespace qos::irq::detail {

constexpr std::uint32_t IRQ_STUB_SIZE = 12;	// must match irq.inc
constexpr std::uint8_t ATTR_ERROR = 0x4F;	// white on red, as an exception

// An interrupt nobody expects: say which, and stop
[[noreturn]] void halt_unexpected(const std::uint32_t vector)
{
	using namespace std::literals;
	vga_attr = ATTR_ERROR;
	if (vga_cursor % 80 != 0) {
		vga_putchar('\n');
	}
	vga_print("UNEXPECTED IRQ, vector 0x"sv);
	vga_printhex(vector, 2);
	for (;;) {
		asm volatile("cli; hlt");
	}
}

} // namespace qos::irq::detail

using namespace qos::irq::detail;

namespace qos::irq {

QOS_CALL void init()
{
	for (std::uint32_t i = 0; i < pic::VECTORS; ++i) {
		idt::set_gate(static_cast<std::uint8_t>(pic::MASTER_VECTOR + i), IRQ_STUBS + i * IRQ_STUB_SIZE, 0);
	}
}

} // namespace qos::irq

QOS_C_CALL void irq_handler(const std::uint32_t vector)
{
	if (vector >= qos::pic::MASTER_VECTOR && vector < qos::pic::MASTER_VECTOR + qos::pic::VECTORS) {
		const auto irq = static_cast<std::uint8_t>(vector - qos::pic::MASTER_VECTOR);
		if (qos::pic::is_spurious(irq)) {
			qos::pic::ignore_spurious(irq);	// a masked 8259 may still do this
			return;
		}
	}
	halt_unexpected(vector);
}
