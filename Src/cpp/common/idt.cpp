// Protected mode IDT (see qos/idt.h)
#include "qos/idt.h"
#include "qos/vga.h"

#include <array>
#include <cstdint>
#include <string_view>

using namespace std::literals;

// idt.inc: EXCEPTIONS stubs of ISR_STUB_SIZE bytes each
extern "C" char ISR_STUBS[];

// Internal to this file
namespace qos::idt::detail {

constexpr std::uint32_t IDT_ENTRIES = 256;	// every vector; unused gates are empty (#GP)
constexpr std::uint32_t EXCEPTIONS = 32;	// vectors 0..31, one stub each
constexpr std::uint32_t ISR_STUB_SIZE = 9;	// must match idt.inc
constexpr std::uint16_t CODE_SELECTOR = 0x08;	// GDT 1
constexpr std::uint8_t GATE_INTERRUPT = 0x8E;	// P(1), DPL(00), 0, Type(1110) interrupt gate (32- or 64-bit by the mode)
constexpr std::uint8_t GATE_DPL_SHIFT = 5;
constexpr std::uint8_t ATTR_EXCEPTION = 0x4F;	// white on red
constexpr std::uint32_t VGA_COLS = 80;
constexpr std::uint32_t VECTOR_PAGE_FAULT = 14;

#if defined(__x86_64__)
// Long mode's gate: the type's value is the same (0xE: interrupt gate),
// the offset 64 bits, and a stack from the TSS if ist isn't 0
struct Gate {
	std::uint16_t offset_low;
	std::uint16_t selector;
	std::uint8_t ist;
	std::uint8_t type_attr;
	std::uint16_t offset_middle;
	std::uint32_t offset_high;
	std::uint32_t reserved;
};
static_assert(sizeof(Gate) == 16);
#else
struct Gate {
	std::uint16_t offset_low;
	std::uint16_t selector;
	std::uint8_t zero;
	std::uint8_t type_attr;
	std::uint16_t offset_high;
};
static_assert(sizeof(Gate) == 8);
#endif

// An address on the exception line: 8 digits, 16 in 64-bit code
[[gnu::always_inline]] inline void print_address(const std::uintptr_t address)
{
	if constexpr (sizeof(address) > sizeof(std::uint32_t)) {
		vga_printhex(static_cast<std::uint32_t>(static_cast<std::uint64_t>(address) >> 32), 8);
	}
	vga_printhex(static_cast<std::uint32_t>(address), 8);
}

// Operand of LIDT
struct [[gnu::packed]] Descriptor {
	std::uint16_t limit;
	std::uintptr_t base;	// LIDT reads 6 bytes in 32-bit code, 10 in 64-bit code
};

alignas(8) std::array<Gate, IDT_ENTRIES> gates;
ExceptionHooks exception_hooks;

constexpr char NAMES[EXCEPTIONS][4] = {
	"#DE", "#DB", "NMI", "#BP", "#OF", "#BR", "#UD", "#NM",
	"#DF", "CSO", "#TS", "#NP", "#SS", "#GP", "#PF", "---",
	"#MF", "#AC", "#MC", "#XM", "#VE", "#CP", "---", "---",
	"---", "---", "---", "---", "#HV", "#VC", "#SX", "---",
};

} // namespace qos::idt::detail

using namespace qos::idt::detail;

namespace qos::idt {

QOS_CALL void set_gate(const std::uint8_t vector, const void *handler, const std::uint8_t dpl)
{
	const auto address = reinterpret_cast<std::uintptr_t>(handler);
#if defined(__x86_64__)
	gates[vector] = Gate{
		static_cast<std::uint16_t>(address),
		CODE_SELECTOR,
		0,
		static_cast<std::uint8_t>(GATE_INTERRUPT | (dpl & 3) << GATE_DPL_SHIFT),
		static_cast<std::uint16_t>(address >> 16),
		static_cast<std::uint32_t>(address >> 32),
		0,
	};
#else
	gates[vector] = Gate{
		static_cast<std::uint16_t>(address),
		CODE_SELECTOR,
		0,
		static_cast<std::uint8_t>(GATE_INTERRUPT | (dpl & 3) << GATE_DPL_SHIFT),
		static_cast<std::uint16_t>(address >> 16),
	};
#endif
}

QOS_CALL void init()
{
	for (std::uint32_t i = 0; i < EXCEPTIONS; ++i) {
		set_gate(static_cast<std::uint8_t>(i), ISR_STUBS + i * ISR_STUB_SIZE, 0);
	}
	// gates EXCEPTIONS.. stay zero (an INT to them: #GP) until set_gate()
	load();
}

QOS_CALL void load()
{
	const Descriptor descriptor{
		sizeof(gates) - 1,
		reinterpret_cast<std::uintptr_t>(gates.data()),
	};
	asm volatile("lidt %0" : : "m"(descriptor));
}

QOS_CALL void set_exception_hooks(const ExceptionHooks &hooks)
{
	exception_hooks = hooks;
}

} // namespace qos::idt

QOS_C_CALL void isr_handler(const qos::idt::Frame *frame)
{
	const bool screen_taken = exception_hooks.take_screen != nullptr && exception_hooks.take_screen(*frame);
	// the newlines in the colour before: a scroll clears the new line in
	// the colour set, and since a program's fault ends only the program,
	// what is printed next goes there
	if (vga_cursor % VGA_COLS != 0) {
		vga_putchar('\n');
	}
	const auto attr = vga_attr;
	vga_attr = ATTR_EXCEPTION;

	vga_print("EXCEPTION "sv);
	vga_printhex(static_cast<std::uint32_t>(frame->vector), 2);
	vga_putchar(' ');
	vga_print(frame->vector < EXCEPTIONS ? std::string_view{NAMES[frame->vector], 3} : "---"sv);
	vga_print("  ERR "sv);
	vga_printhex(static_cast<std::uint32_t>(frame->error), 8);
	vga_print("  AT "sv);
	vga_printhex(static_cast<std::uint32_t>(frame->cs), 4);
	vga_putchar(':');
#if defined(__x86_64__)
	print_address(frame->rip);
#else
	print_address(frame->eip);
#endif

	if (frame->vector == VECTOR_PAGE_FAULT) {
		// the linear address that couldn't be translated
		std::uintptr_t cr2;
		asm volatile("mov %0, cr2" : "=r"(cr2));
		vga_print("  CR2 "sv);
		print_address(cr2);
	}
	if (exception_hooks.note != nullptr) {
		exception_hooks.note();
	}
	vga_attr = attr;	// other processors may go on printing
	vga_putchar('\n');
	if (exception_hooks.release_screen != nullptr) {
		exception_hooks.release_screen(*frame, screen_taken);
	}
	if (exception_hooks.end != nullptr) {
		exception_hooks.end(*frame);
	}

	for (;;) {
		asm volatile("cli\n\thlt");
	}
}
