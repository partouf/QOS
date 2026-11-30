// Protected mode IDT (see qos/idt.h)
#include "qos/idt.h"
#include "qos/vga.h"

#include <array>
#include <cstdint>
#include <string_view>

using namespace std::literals;

// idt.inc: IDT_ENTRIES stubs of ISR_STUB_SIZE bytes each
extern "C" char ISR_STUBS[];

// Internal to this file
namespace qos::idt::detail {

constexpr std::uint32_t IDT_ENTRIES = 32;
constexpr std::uint32_t ISR_STUB_SIZE = 9;	// must match idt.inc
constexpr std::uint16_t CODE_SELECTOR = 0x08;	// GDT 1
constexpr std::uint8_t GATE_INT32 = 0x8E;	// P(1), DPL(00), 0, Type(1110) 32bit interrupt gate
constexpr std::uint8_t ATTR_EXCEPTION = 0x4F;	// white on red
constexpr std::uint32_t VGA_COLS = 80;
constexpr std::uint32_t VECTOR_PAGE_FAULT = 14;

struct Gate {
	std::uint16_t offset_low;
	std::uint16_t selector;
	std::uint8_t zero;
	std::uint8_t type_attr;
	std::uint16_t offset_high;
};
static_assert(sizeof(Gate) == 8);

// Operand of LIDT
struct [[gnu::packed]] Descriptor {
	std::uint16_t limit;
	std::uint32_t base;
};

alignas(8) std::array<Gate, IDT_ENTRIES> gates;

constexpr char NAMES[IDT_ENTRIES][4] = {
	"#DE", "#DB", "NMI", "#BP", "#OF", "#BR", "#UD", "#NM",
	"#DF", "CSO", "#TS", "#NP", "#SS", "#GP", "#PF", "---",
	"#MF", "#AC", "#MC", "#XM", "#VE", "#CP", "---", "---",
	"---", "---", "---", "---", "#HV", "#VC", "#SX", "---",
};

} // namespace qos::idt::detail

using namespace qos::idt::detail;

namespace qos::idt {

QOS_CALL void init()
{
	for (std::uint32_t i = 0; i < IDT_ENTRIES; ++i) {
		const auto handler = reinterpret_cast<std::uintptr_t>(ISR_STUBS + i * ISR_STUB_SIZE);
		gates[i] = Gate{
			static_cast<std::uint16_t>(handler),
			CODE_SELECTOR,
			0,
			GATE_INT32,
			static_cast<std::uint16_t>(handler >> 16),
		};
	}

	const Descriptor descriptor{
		sizeof(gates) - 1,
		reinterpret_cast<std::uintptr_t>(gates.data()),
	};
	asm volatile("lidt %0" : : "m"(descriptor));
}

} // namespace qos::idt

QOS_C_CALL void isr_handler(const qos::idt::Frame *frame)
{
	vga_attr = ATTR_EXCEPTION;
	if (vga_cursor % VGA_COLS != 0) {
		vga_putchar('\n');
	}

	vga_print("EXCEPTION "sv);
	vga_printhex(frame->vector, 2);
	vga_putchar(' ');
	vga_print(std::string_view{NAMES[frame->vector % IDT_ENTRIES], 3});
	vga_print("  ERR "sv);
	vga_printhex(frame->error, 8);
	vga_print("  AT "sv);
	vga_printhex(frame->cs, 4);
	vga_putchar(':');
	vga_printhex(frame->eip, 8);

	if (frame->vector == VECTOR_PAGE_FAULT) {
		// the linear address that couldn't be translated
		std::uint32_t cr2;
		asm volatile("mov %0, cr2" : "=r"(cr2));
		vga_print("  CR2 "sv);
		vga_printhex(cr2, 8);
	}

	for (;;) {
		asm volatile("cli\n\thlt");
	}
}
